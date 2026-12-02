/*
 * spi-logger: a generic, instrumented SPI target stub
 *
 * Not a model of any chip. It stands in for an SPI peripheral whose
 * register map is not modelled (or not public), so that the guest's
 * driver finds something on the bus and every transfer can be watched:
 *
 * - Logs each byte (trace events spi_logger_*) and each transaction, from
 *   chip select assertion to deassertion, as one line of hex on an
 *   optional chardev ("chardev" property, for example
 *   -chardev file,id=spilog,path=spi.log):
 *       cs=<N> len=<bytes> tx=<hex> rx=<hex>
 *   Lines are cut after 4096 bytes ("..." appended); len is always exact.
 * - Read-only QOM properties "transactions", "last-tx" and "last-rx"
 *   (hex) for tests (qom-get).
 * - Answers reads from one of two sources:
 *   pattern mode (addr-bytes=0, the default): byte i of a transaction is
 *     answered with byte i mod n of "pattern" (hex string, default "ff").
 *   memory mode (addr-bytes=1..4): the first addr-bytes bytes of a
 *     transaction are an address, most significant byte first. If
 *     "read-mask" is not 0 and the address has any of its bits set, the
 *     transaction is a read; those bits are cleared, then the address is
 *     shifted right by "addr-shift" and taken modulo "size". After
 *     "dummy-bytes" more bytes, each byte is answered from the memory at
 *     the address (which then increments) and, unless the transaction is
 *     a read, the byte written replaces it. Bytes of the address and dummy
 *     phases are answered from "pattern". The memory is "size" bytes
 *     (default 256) of "fill" (default 0), then "table" is applied:
 *     "ADDR=HEX[,ADDR=HEX...]", for example "0x0=9068,0x10=00ff" puts
 *     90 68 at 0 and 00 ff at 0x10.
 *
 * A target on an SSI bus: -device spi-logger,bus=<bus>,cs=<N>,... The
 * chip select is the SSI_GPIO_CS input, active low (SSI_CS_LOW).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "hw/ssi/ssi.h"
#include "chardev/char-fe.h"
#include "migration/vmstate.h"
#include "qemu/cutils.h"
#include "qemu/module.h"
#include "qom/object.h"
#include "trace.h"

#define TYPE_SPI_LOGGER "spi-logger"
OBJECT_DECLARE_SIMPLE_TYPE(SPILoggerState, SPI_LOGGER)

#define SPI_LOGGER_LOG_MAX 4096

struct SPILoggerState {
    SSIPeripheral parent_obj;

    /* properties */
    CharFrontend chr;
    char *pattern_str;
    char *table_str;
    uint32_t size;
    uint8_t fill;
    uint8_t addr_bytes;
    uint8_t addr_shift;
    uint8_t dummy_bytes;
    uint32_t read_mask;

    /* parsed */
    uint8_t *pattern;
    uint32_t pattern_len;
    uint8_t *mem;

    /* transaction state */
    uint32_t pos;
    uint32_t addr;
    bool is_read;
    uint32_t transactions;
    GByteArray *tx_log;
    GByteArray *rx_log;
    char *last_tx;
    char *last_rx;
};

static uint8_t *spi_logger_parse_hex(const char *str, uint32_t *len,
                                     Error **errp)
{
    g_autoptr(GByteArray) a = g_byte_array_new();
    const char *p = str;

    while (*p) {
        unsigned v;
        int n = 0;

        if (*p == ' ' || *p == ':' || *p == '.') {
            p++;
            continue;
        }
        if (!g_ascii_isxdigit(p[0]) || !g_ascii_isxdigit(p[1]) ||
            sscanf(p, "%2x%n", &v, &n) != 1 || n != 2) {
            error_setg(errp, "spi-logger: bad hex byte at \"%s\"", p);
            return NULL;
        }
        g_byte_array_append(a, (uint8_t *)&(uint8_t){ v }, 1);
        p += 2;
    }
    *len = a->len;
    return g_byte_array_free(g_steal_pointer(&a), false);
}

static bool spi_logger_parse_table(SPILoggerState *s, Error **errp)
{
    g_auto(GStrv) entries = g_strsplit(s->table_str, ",", -1);

    for (char **e = entries; *e; e++) {
        g_autofree uint8_t *bytes = NULL;
        const char *eq = strchr(*e, '=');
        g_autofree char *astr = NULL;
        uint64_t addr;
        uint32_t len;

        if (!**e) {
            continue;
        }
        if (!eq) {
            error_setg(errp, "spi-logger: table entry \"%s\" is not "
                       "ADDR=HEX", *e);
            return false;
        }
        astr = g_strndup(*e, eq - *e);
        if (qemu_strtou64(astr, NULL, 0, &addr) < 0 || addr >= s->size) {
            error_setg(errp, "spi-logger: bad table address \"%s\" "
                       "(size %u)", astr, s->size);
            return false;
        }
        bytes = spi_logger_parse_hex(eq + 1, &len, errp);
        if (!bytes) {
            return false;
        }
        for (uint32_t i = 0; i < len; i++) {
            s->mem[(addr + i) % s->size] = bytes[i];
        }
    }
    return true;
}

static void spi_logger_flush(SPILoggerState *s)
{
    uint32_t len = s->pos;

    if (!len) {
        return;
    }
    g_free(s->last_tx);
    g_free(s->last_rx);
    s->last_tx = g_malloc0(s->tx_log->len * 2 + 1);
    s->last_rx = g_malloc0(s->rx_log->len * 2 + 1);
    for (uint32_t i = 0; i < s->tx_log->len; i++) {
        sprintf(s->last_tx + 2 * i, "%02x", s->tx_log->data[i]);
        sprintf(s->last_rx + 2 * i, "%02x", s->rx_log->data[i]);
    }
    s->transactions++;
    trace_spi_logger_transaction(s->parent_obj.cs_index, len, s->last_tx,
                                 s->last_rx);
    if (qemu_chr_fe_backend_connected(&s->chr)) {
        g_autofree char *line = g_strdup_printf(
            "cs=%u len=%u tx=%s%s rx=%s%s\n", s->parent_obj.cs_index, len,
            s->last_tx, len > SPI_LOGGER_LOG_MAX ? "..." : "",
            s->last_rx, len > SPI_LOGGER_LOG_MAX ? "..." : "");
        qemu_chr_fe_write_all(&s->chr, (const uint8_t *)line, strlen(line));
    }
    g_byte_array_set_size(s->tx_log, 0);
    g_byte_array_set_size(s->rx_log, 0);
}

static int spi_logger_set_cs(SSIPeripheral *dev, bool level)
{
    SPILoggerState *s = SPI_LOGGER(dev);

    /* SSI_CS_LOW: a high level deselects and ends the transaction */
    trace_spi_logger_cs(dev->cs_index, !level);
    if (level) {
        spi_logger_flush(s);
    }
    s->pos = 0;
    s->addr = 0;
    s->is_read = false;
    return 0;
}

static uint32_t spi_logger_transfer(SSIPeripheral *dev, uint32_t val)
{
    SPILoggerState *s = SPI_LOGGER(dev);
    uint8_t tx = val;
    uint8_t rx = s->pattern[s->pos % s->pattern_len];
    uint32_t data_start = s->addr_bytes + s->dummy_bytes;

    if (s->addr_bytes) {
        if (s->pos < s->addr_bytes) {
            s->addr = (s->addr << 8) | tx;
            if (s->pos + 1 == s->addr_bytes) {
                if (s->read_mask && (s->addr & s->read_mask)) {
                    s->is_read = true;
                }
                s->addr = ((s->addr & ~s->read_mask) >> s->addr_shift) %
                          s->size;
                trace_spi_logger_addr(dev->cs_index, s->addr, s->is_read);
            }
        } else if (s->pos >= data_start) {
            rx = s->mem[s->addr];
            if (!s->is_read) {
                s->mem[s->addr] = tx;
            }
            s->addr = (s->addr + 1) % s->size;
        }
    }
    trace_spi_logger_byte(dev->cs_index, s->pos, tx, rx);
    if (s->tx_log->len < SPI_LOGGER_LOG_MAX) {
        g_byte_array_append(s->tx_log, &tx, 1);
        g_byte_array_append(s->rx_log, &rx, 1);
    }
    s->pos++;
    return rx;
}

static void spi_logger_realize(SSIPeripheral *dev, Error **errp)
{
    SPILoggerState *s = SPI_LOGGER(dev);

    if (s->addr_bytes > 4) {
        error_setg(errp, "spi-logger: addr-bytes must be 0 to 4");
        return;
    }
    if (!s->size) {
        error_setg(errp, "spi-logger: size must not be 0");
        return;
    }
    s->pattern = spi_logger_parse_hex(s->pattern_str ? s->pattern_str : "ff",
                                      &s->pattern_len, errp);
    if (!s->pattern) {
        return;
    }
    if (!s->pattern_len) {
        error_setg(errp, "spi-logger: pattern is empty");
        return;
    }
    s->mem = g_malloc(s->size);
    memset(s->mem, s->fill, s->size);
    if (s->table_str && !spi_logger_parse_table(s, errp)) {
        return;
    }
    s->tx_log = g_byte_array_new();
    s->rx_log = g_byte_array_new();
    s->last_tx = g_strdup("");
    s->last_rx = g_strdup("");
}

static char *spi_logger_get_last_tx(Object *obj, Error **errp)
{
    return g_strdup(SPI_LOGGER(obj)->last_tx ?: "");
}

static char *spi_logger_get_last_rx(Object *obj, Error **errp)
{
    return g_strdup(SPI_LOGGER(obj)->last_rx ?: "");
}

static void spi_logger_init(Object *obj)
{
    SPILoggerState *s = SPI_LOGGER(obj);

    object_property_add_uint32_ptr(obj, "transactions", &s->transactions,
                                   OBJ_PROP_FLAG_READ);
}

static const VMStateDescription vmstate_spi_logger = {
    .name = TYPE_SPI_LOGGER,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_SSI_PERIPHERAL(parent_obj, SPILoggerState),
        VMSTATE_VBUFFER_UINT32(mem, SPILoggerState, 0, NULL, size),
        VMSTATE_UINT32(pos, SPILoggerState),
        VMSTATE_UINT32(addr, SPILoggerState),
        VMSTATE_BOOL(is_read, SPILoggerState),
        VMSTATE_UINT32(transactions, SPILoggerState),
        VMSTATE_END_OF_LIST()
    }
};

static const Property spi_logger_properties[] = {
    DEFINE_PROP_CHR("chardev", SPILoggerState, chr),
    DEFINE_PROP_STRING("pattern", SPILoggerState, pattern_str),
    DEFINE_PROP_STRING("table", SPILoggerState, table_str),
    DEFINE_PROP_UINT32("size", SPILoggerState, size, 256),
    DEFINE_PROP_UINT8("fill", SPILoggerState, fill, 0),
    DEFINE_PROP_UINT8("addr-bytes", SPILoggerState, addr_bytes, 0),
    DEFINE_PROP_UINT8("addr-shift", SPILoggerState, addr_shift, 0),
    DEFINE_PROP_UINT8("dummy-bytes", SPILoggerState, dummy_bytes, 0),
    DEFINE_PROP_UINT32("read-mask", SPILoggerState, read_mask, 0),
};

static void spi_logger_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    SSIPeripheralClass *k = SSI_PERIPHERAL_CLASS(oc);

    k->realize = spi_logger_realize;
    k->transfer = spi_logger_transfer;
    k->set_cs = spi_logger_set_cs;
    k->cs_polarity = SSI_CS_LOW;
    dc->vmsd = &vmstate_spi_logger;
    dc->desc = "Generic logging SPI target (instrumented stub)";
    device_class_set_props(dc, spi_logger_properties);
    object_class_property_add_str(oc, "last-tx", spi_logger_get_last_tx,
                                  NULL);
    object_class_property_add_str(oc, "last-rx", spi_logger_get_last_rx,
                                  NULL);
    set_bit(DEVICE_CATEGORY_MISC, dc->categories);
}

static const TypeInfo spi_logger_types[] = {
    {
        .name = TYPE_SPI_LOGGER,
        .parent = TYPE_SSI_PERIPHERAL,
        .instance_size = sizeof(SPILoggerState),
        .instance_init = spi_logger_init,
        .class_init = spi_logger_class_init,
    },
};

DEFINE_TYPES(spi_logger_types)
