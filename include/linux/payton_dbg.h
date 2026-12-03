/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _PAYTON_DBG_H
#define _PAYTON_DBG_H
#include <linux/types.h>
void payton_dbg(int stage, u32 color);
void payton_dbg_linear(void);
void payton_con_clear(void);
void payton_dbg_panic_log(void);
extern bool payton_panic_on_reboot;
/* status squares, top right, repainted every dump period */
#define PAYTON_ST_YELLOW	0xffffd000
#define PAYTON_ST_GREEN		0xff00c000
#define PAYTON_ST_RED		0xffff0000
void payton_status(int idx, u32 color);
void payton_dbg_sync(const char *what);
#endif
