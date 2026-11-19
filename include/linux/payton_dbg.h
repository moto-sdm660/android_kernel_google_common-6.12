/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _PAYTON_DBG_H
#define _PAYTON_DBG_H
#include <linux/types.h>
void payton_dbg(int stage, u32 color);
void payton_dbg_linear(void);
void payton_dbg_panic_log(void);
#endif
