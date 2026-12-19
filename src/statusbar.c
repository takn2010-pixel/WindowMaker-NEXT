/* statusbar.c - Top status bar for Window Maker (WMfork-NEXT)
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

#include "wconfig.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <WINGs/WINGs.h>

#include "WindowMaker.h"
#include "dialog.h"   /* ファイル先頭の #include 群に追加 */
#include "window.h"
#include "screen.h"
#include "wcore.h"
#include "stacking.h"
#include "misc.h"
#include "menu.h"
#include "framewin.h"
#include "statusbar.h"

#define UPDATE_INTERVAL_MS 5000

/* 戻り値: 0〜100 の残量。バッテリーが見つからない場合は -1 */
static int read_battery_info(int *is_charging)
{
    const char *bat_dirs[] = {
        "/sys/class/power_supply/BAT0",
        "/sys/class/power_supply/BAT1",
        NULL
    };
    int i;

    if (is_charging)
        *is_charging = 0;

    for (i = 0; bat_dirs[i] != NULL; i++) {
        char path[128];
        FILE *fp;
        int pct = -1;

        /* 残量取得 */
        snprintf(path, sizeof(path), "%s/capacity", bat_dirs[i]);
        fp = fopen(path, "r");
        if (!fp)
            continue;
        if (fscanf(fp, "%d", &pct) != 1)
            pct = -1;
        fclose(fp);

        if (pct < 0)
            continue;
        if (pct > 100)
            pct = 100;

        /* 充電状態取得 */
        if (is_charging) {
            char status[32];
            snprintf(path, sizeof(path), "%s/status", bat_dirs[i]);
            fp = fopen(path, "r");
            if (fp) {
                if (fgets(status, sizeof(status), fp)) {
                    if (strncmp(status, "Charging", 8) == 0)
                        *is_charging = 1;
                }
                fclose(fp);
            }
        }

        return pct;
    }

    return -1;
}

static void format_battery_gauge(char *buf, size_t size, int pct, int is_charging)
{
    char gauge[13];
    int hashes;
    int i;

    if (pct < 0) {
        snprintf(buf, size, "AC Power");
        return;
    }

    /* 0~19: 1個, 20~29: 2個, ... 90~99: 9個, 100: 10個 */
    if (pct < 20)
        hashes = 1;
    else
        hashes = pct / 10;

    if (hashes > 10)
        hashes = 10;

    gauge[0] = '[';
    for (i = 0; i < 10; i++) {
        if (i < hashes) {
            gauge[1 + i] = '#';
        } else if (is_charging) {
            /* 最後のマスだけ '>' にし、その手前を '-' で埋める */
            gauge[1 + i] = (i == 9) ? '>' : '-';
        } else {
            gauge[1 + i] = ' ';
        }
    }
    gauge[11] = ']';
    gauge[12] = '\0';

    /* 数字 + スペース + ゲージ を連結して出力 */
    snprintf(buf, size, "%3d%% %s", pct, gauge);
}

static int read_battery_percent(void)
{
    const char *paths[] = {
        "/sys/class/power_supply/BAT0/capacity",
        "/sys/class/power_supply/BAT1/capacity",
        NULL
    };
    FILE *fp;
    int pct = -1;
    int i;

    for (i = 0; paths[i] != NULL; i++) {
        fp = fopen(paths[i], "r");
        if (fp) {
            if (fscanf(fp, "%d", &pct) != 1)
                pct = -1;
            fclose(fp);
            break;
        }
    }
    return pct;
}

static void update_status_data(WStatusBar *bar)
{
    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);

    bar->battery_pct = read_battery_percent();
    strftime(bar->time_str, sizeof(bar->time_str), "%a %b %e, %Y  %l:%M %p", tm_info);
}

static void paint_statusbar(WStatusBar *bar)
{
    WScreen *scr = bar->screen_ptr;
    Window win = bar->core->window;
    int w = bar->core->width;
    int h = bar->core->height;
    WMFont *font = scr->info_text_font ? scr->info_text_font : scr->title_font;
    int text_y = (h - WMFontHeight(font)) / 2;
    char bat_buf[64];
    const char *power_label = "Power Settings";
    int time_w, power_w;

    /* 背景（NeXTSTEP風のグレーとベベル枠） */
    XSetForeground(dpy, scr->draw_gc, scr->light_pixel);
    XFillRectangle(dpy, win, scr->draw_gc, 0, 0, w, h);

    /* 上・左にハイライト、下・右にシャドウを描画 */
    XSetForeground(dpy, scr->draw_gc, scr->white_pixel);
    XDrawLine(dpy, win, scr->draw_gc, 0, 0, w - 1, 0);
    XDrawLine(dpy, win, scr->draw_gc, 0, 0, 0, h - 1);

    XSetForeground(dpy, scr->draw_gc, scr->dark_pixel);
    XDrawLine(dpy, win, scr->draw_gc, 0, h - 2, w - 1, h - 2);
    XSetForeground(dpy, scr->draw_gc, scr->black_pixel);
    XDrawLine(dpy, win, scr->draw_gc, 0, h - 1, w - 1, h - 1);

    /* 左：バッテリー表示 */
    /* 左：バッテリー表示 */
    {
        int is_charging = 0;
        int bat_pct = read_battery_info(&is_charging);

        format_battery_gauge(bat_buf, sizeof(bat_buf), bat_pct, is_charging);
    }
    WMDrawString(scr->wmscreen, win, scr->black, font, 12, text_y, bat_buf, strlen(bat_buf));

    /* 中央：日時 */
    time_w = WMWidthOfString(font, bar->time_str, strlen(bar->time_str));
    WMDrawString(scr->wmscreen, win, scr->black, font,
                 (w - time_w) / 2, text_y, bar->time_str, strlen(bar->time_str));

    /* 右：Power Settings ボタン */
    power_w = WMWidthOfString(font, power_label, strlen(power_label));
    bar->power_btn_width = power_w + 16;
    bar->power_btn_x = w - bar->power_btn_width - 8;

    WMDrawString(scr->wmscreen, win, scr->black, font,
                 bar->power_btn_x + 8, text_y, power_label, strlen(power_label));
}

static void statusbar_expose(WObjDescriptor *desc, XEvent *event)
{
    (void) event;
    paint_statusbar((WStatusBar *) desc->parent);
}

static void exec_power_cmd(WMenu *menu, WMenuEntry *entry)
{
    const char *cmd = (const char *) entry->clientdata;
    WScreen *scr = menu->frame->screen_ptr;
    int res;

    if (!cmd)
        return;

    res = wMessageDialog(scr,
                         entry->text,
                         "Are you sure you want to proceed?",
                         "Yes", "No", NULL);

    if (res == WAPRDefault) {
        if (system(cmd) == -1) {
            /* 実行失敗時は無視 */
        }
    }
}

static WMenu *create_power_menu(WScreen *scr)
{
    WMenu *menu;

    menu = wMenuCreate(scr, "Power Settings", False);
    if (!menu)
        return NULL;

    wMenuAddCallback(menu, "Shut Down", exec_power_cmd, "systemctl poweroff &");
    wMenuAddCallback(menu, "Restart", exec_power_cmd, "systemctl reboot &");
    wMenuAddCallback(menu, "Suspend", exec_power_cmd, "systemctl suspend &");
    wMenuAddCallback(menu, "Hibernate", exec_power_cmd, "systemctl hibernate &");
    wMenuAddCallback(menu, "Hybrid Sleep", exec_power_cmd, "systemctl hybrid-sleep &");

    wMenuRealize(menu);
    return menu;
}

static void statusbar_mousedown(WObjDescriptor *desc, XEvent *event)
{
    WStatusBar *bar = (WStatusBar *) desc->parent;
    WScreen *scr = bar->screen_ptr;

    if (event->xbutton.button == Button1) {
        if (event->xbutton.x >= bar->power_btn_x &&
            event->xbutton.x <= bar->power_btn_x + bar->power_btn_width) {
            int menu_x, menu_y;

        if (!bar->power_menu)
            bar->power_menu = create_power_menu(scr);

            if (bar->power_menu) {
                if (bar->power_menu->flags.mapped) {
                    wMenuUnmap(bar->power_menu);
                } else {
                    /* クリック位置からバー上のボタン左下（画面絶対座標）を算出 */
                    menu_x = event->xbutton.x_root - event->xbutton.x + bar->power_btn_x;
                    menu_y = event->xbutton.y_root - event->xbutton.y + bar->core->height;
                    wMenuMapAt(bar->power_menu, menu_x, menu_y, False);
                }
            }
            }
    }
}

static void statusbar_timer_cb(void *data)
{
    WStatusBar *bar = (WStatusBar *) data;

    update_status_data(bar);
    paint_statusbar(bar);
    bar->timer = WMAddTimerHandler(UPDATE_INTERVAL_MS, statusbar_timer_cb, bar);
}

void wStatusBarUpdateLayout(WStatusBar *bar)
{
    WScreen *scr = bar->screen_ptr;

    wCoreConfigure(bar->core, 0, 0, scr->scr_width, STATUSBAR_HEIGHT);
    paint_statusbar(bar);
}

WStatusBar *wStatusBarCreate(WScreen *scr)
{
    WStatusBar *bar;

    bar = wmalloc(sizeof(WStatusBar));
    bar->screen_ptr = scr;

    bar->core = wCoreCreateTopLevel(scr, 0, 0, scr->scr_width, STATUSBAR_HEIGHT,
                                    0, scr->w_depth, scr->w_visual, scr->w_colormap,
                                    scr->light_pixel);

    bar->core->descriptor.handle_expose = statusbar_expose;
    bar->core->descriptor.handle_mousedown = statusbar_mousedown;
    bar->core->descriptor.parent_type = WCLASS_FRAME;
    bar->core->descriptor.parent = bar;

    XSelectInput(dpy, bar->core->window, ExposureMask | ButtonPressMask);

    bar->core->stacking = wmalloc(sizeof(WStacking));
    bar->core->stacking->above = NULL;
    bar->core->stacking->under = NULL;
    bar->core->stacking->child_of = NULL;
    bar->core->stacking->window_level = WMDockLevel;
    AddToStackList(bar->core);

    update_status_data(bar);
    wStatusBarUpdateLayout(bar);
    XMapWindow(dpy, bar->core->window);

    bar->timer = WMAddTimerHandler(UPDATE_INTERVAL_MS, statusbar_timer_cb, bar);

    return bar;
}

void wStatusBarDestroy(WStatusBar *bar)
{
    if (!bar)
        return;
    if (bar->timer)
        WMDeleteTimerHandler(bar->timer);
    if (bar->power_menu) {
        wMenuDestroy(bar->power_menu, True);
        bar->power_menu = NULL;
    }
    if (bar->core) {
        if (bar->core->stacking) {
            RemoveFromStackList(bar->core);
            wfree(bar->core->stacking);
            bar->core->stacking = NULL;
        }
        wCoreDestroy(bar->core);
    }
    wfree(bar);
}
