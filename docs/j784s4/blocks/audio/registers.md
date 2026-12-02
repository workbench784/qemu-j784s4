<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# audio: registers

The registers of this block that the model holds, from TI's J784S4 TRM (SPRUJ52): 54 rows.
Offsets are from the instance base; resets and access as TI gives them.

| Instance (base) | Register | Offset | Access |
|---|---|---|---|
| ATL0 | ATL_MMR_REVISION | 0x000 | R, 0A072100h |
| ATL0 | ATL_MMR_ATLi_PPMR | 0x200 + 0x80 i | R/W, 0 |
| ATL0 | ATL_MMR_ATLi_BBSR | 0x204 + 0x80 i | R, 0 (the measured sample count) |
| ATL0 | ATL_MMR_ATLi_ATLCR | 0x208 + 0x80 i | R/W, 18h |
| ATL0 | ATL_MMR_ATLi_SWEN | 0x210 + 0x80 i | R/W, 0 (enable) |
| ATL0 | ATL_MMR_ATLi_BWSMUX | 0x214 + 0x80 i | R/W, 0 |
| ATL0 | ATL_MMR_ATLi_AWSMUX | 0x218 + 0x80 i | R/W, 0 |
| ATL0 | ATL_MMR_ATLi_PCLKMUX | 0x21C + 0x80 i | R/W, 0 |
| MCASP0 | MCASP_PID | 0x000 | R, 44307B02h |
| MCASP0 | MCASP_PWRIDLESYSCONFIG | 0x004 | R/W, 2h (IDLE_MODE, smart idle) |
| MCASP0 | MCASP_PFUNC | 0x010 | R/W, 0 (pins as McASP or GPIO) |
| MCASP0 | MCASP_PDIR | 0x014 | R/W, 0 |
| MCASP0 | MCASP_PDOUT | 0x018 | R/W, 0 |
| MCASP0 | MCASP_PDIN | 0x01C | R/W in the sheet, 0; TI: the pins' levels |
| MCASP0 | MCASP_PDCLR | 0x020 | R/W, 0; TI: alias of PDOUT (write 1 clears) |
| MCASP0 | MCASP_GBLCTL | 0x044 |  |
| MCASP0 | MCASP_AMUTE | 0x048 | R/W, 0 |
| MCASP0 | MCASP_DLBCTL | 0x04C | R/W, 0 |
| MCASP0 | MCASP_DITCTL | 0x050 | R/W, 0 |
| MCASP0 | MCASP_RGBLCTL | 0x060 | R/W bits 4:0, others read GBLCTL; TI: alias of GBLCTL |
| MCASP0 | MCASP_RMASK | 0x064 | R/W, 0 |
| MCASP0 | MCASP_RFMT | 0x068 | R/W, 0 |
| MCASP0 | MCASP_AFSRCTL | 0x06C | R/W, 0 |
| MCASP0 | MCASP_ACLKRCTL | 0x070 | R/W, 20h |
| MCASP0 | MCASP_AHCLKRCTL | 0x074 | R/W, 8000h |
| MCASP0 | MCASP_RTDM | 0x078 | R/W, 0 |
| MCASP0 | MCASP_RINTCTL | 0x07C | R/W, 0 |
| MCASP0 | MCASP_RSTAT | 0x080 | R/W1TC flags, RERR R/W, RTDMSLOT R; 0 |
| MCASP0 | MCASP_RSLOT | 0x084 | R, 0 |
| MCASP0 | MCASP_RCLKCHK | 0x088 | R/W, 0 (RCNT R) |
| MCASP0 | MCASP_PIDTCTL | 0x08C | R/W, 0 (RDATDMA) |
| MCASP0 | MCASP_XGBLCTL | 0x0A0 | R/W bits 12:8; TI: alias of GBLCTL |
| MCASP0 | MCASP_XMASK | 0x0A4 | R/W, 0 |
| MCASP0 | MCASP_XFMT | 0x0A8 | R/W, 0 |
| MCASP0 | MCASP_AFSXCTL | 0x0AC | R/W, 0 |
| MCASP0 | MCASP_ACLKXCTL | 0x0B0 | R/W, 60h |
| MCASP0 | MCASP_AHCLKXCTL | 0x0B4 | R/W, 8000h |
| MCASP0 | MCASP_XTDM | 0x0B8 | R/W, 0 |
| MCASP0 | MCASP_XINTCTL | 0x0BC | R/W, 0 |
| MCASP0 | MCASP_XSTAT | 0x0C0 | R/W1TC flags, XERR R/W, XTDMSLOT R; 0 |
| MCASP0 | MCASP_XSLOT | 0x0C4 | R, 17Fh |
| MCASP0 | MCASP_XCLKCHK | 0x0C8 | R/W, 0 (XCNT R) |
| MCASP0 | MCASP_XEVTCTL | 0x0CC | R/W, 0 (XDATDMA) |
| MCASP0 | MCASP_DITCSRA0-5 (6) | 0x100-0x114 | R/W, 0 |
| MCASP0 | MCASP_DITCSRB0-5 (6) | 0x118-0x12C | R/W, 0 |
| MCASP0 | MCASP_DITUDRA0-5 (6) | 0x130-0x144 | R/W, 0 |
| MCASP0 | MCASP_DITUDRB0-5 (6) | 0x148-0x15C | R/W, 0 |
| MCASP0 | MCASP_SRCTL0-15 (16) | 0x180 + 4 k | DISMOD, SRMOD R/W; XRDY, RRDY R; 0 |
| MCASP0 | MCASP_XBUF0-15 (16) | 0x200 + 4 k | R/W, 0 (the serializers' transmit buffers) |
| MCASP0 | MCASP_RBUF0-15 (16) | 0x280 + 4 k | R/W, 0 (receive buffers) |
| MCASP0 | MCASP_WFIFOCTL | 0x1000 | R/W, 1004h (WNUMEVT, WNUMDMA, WENA) |
| MCASP0 | MCASP_WFIFOSTS | 0x1004 | R, 0 (WLVL) |
| MCASP0 | MCASP_RFIFOCTL | 0x1008 | R/W, 1004h |
| MCASP0 | MCASP_RFIFOSTS | 0x100C | R, 0 (RLVL) |
