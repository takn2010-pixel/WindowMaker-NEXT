/* statusbar.h - Top status bar for Window Maker (WMfork-NEXT)
 *
 *  Copyright (c) 2026 NOK.T
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, see <https://www.gnu.org/licenses/>.
 */

#ifndef WMSTATUSBAR_H_
#define WMSTATUSBAR_H_

#include "screen.h"
#include "wcore.h"

#define STATUSBAR_HEIGHT 28

struct WMenu;

typedef struct WStatusBar {
    WCoreWindow *core;
    WScreen *screen_ptr;
    WMHandlerID *timer;
    struct WMenu *power_menu;
    struct WMenu *net_menu;   /* ← これを追加 */
    int power_btn_x;
    int power_btn_width;
    /* 右（Power Settings の左隣）：Network ボタン */
    int net_btn_x;
    int net_btn_width;
    int battery_pct;
    char time_str[64];
} WStatusBar;

WStatusBar *wStatusBarCreate(WScreen *scr);
void wStatusBarDestroy(WStatusBar *bar);
void wStatusBarUpdateLayout(WStatusBar *bar);

#endif
