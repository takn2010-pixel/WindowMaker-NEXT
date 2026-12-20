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

typedef enum {
    NET_BACKEND_NONE = 0,
    NET_BACKEND_NMCLI,
    NET_BACKEND_IWCTL
} NetBackend;

typedef struct {
    char ssid[128];
    int signal;       /* 0-100, -1 if unknown */
    int in_use;       /* 1 if connected */
    int secured;      /* 1 if locked/encrypted */
} WifiNetwork;

#define MAX_WIFI_LIST 24

static int is_net_dryrun(void)
{
    const char *env = getenv("WM_NET_DRYRUN");
    return (env && env[0] == '1');
}

static NetBackend detect_net_backend(void)
{
    if (system("command -v nmcli >/dev/null 2>&1 && nmcli -t -f STATE general >/dev/null 2>&1") == 0)
        return NET_BACKEND_NMCLI;
    if (system("command -v iwctl >/dev/null 2>&1") == 0)
        return NET_BACKEND_IWCTL;
    return NET_BACKEND_NONE;
}

static int run_net_cmd(const char *cmd)
{
    if (is_net_dryrun()) {
        fprintf(stderr, "[WMfork-NEXT DRYRUN] %s\n", cmd);
        return 0;
    }
    return system(cmd);
}

static int get_ethernet_status(NetBackend backend, char *iface_out, size_t iface_size)
{
    FILE *fp;
    char line[256];

    iface_out[0] = '\0';

    if (backend == NET_BACKEND_NMCLI) {
        fp = popen("nmcli -t -f DEVICE,TYPE,STATE device 2>/dev/null", "r");
        if (!fp)
            return 0;
        while (fgets(line, sizeof(line), fp)) {
            char *dev = strtok(line, ":");
            char *type = strtok(NULL, ":");
            char *state = strtok(NULL, ":\n");
            if (dev && type && state &&
                strcmp(type, "ethernet") == 0 &&
                strcmp(state, "connected") == 0) {
                snprintf(iface_out, iface_size, "%s", dev);
            pclose(fp);
            return 1;
                }
        }
        pclose(fp);
    }
    return 0;
}

static int get_wifi_status(NetBackend backend, char *iface_out, size_t iface_size)
{
    FILE *fp;
    char line[256];

    iface_out[0] = '\0';

    if (backend == NET_BACKEND_NMCLI) {
        fp = popen("nmcli -t -f DEVICE,TYPE,STATE device 2>/dev/null", "r");
        if (!fp)
            return 0;
        while (fgets(line, sizeof(line), fp)) {
            char *dev = strtok(line, ":");
            char *type = strtok(NULL, ":");
            char *state = strtok(NULL, ":\n");
            if (dev && type && state &&
                strcmp(type, "wifi") == 0 &&
                strcmp(state, "connected") == 0) {
                snprintf(iface_out, iface_size, "%s", dev);
            pclose(fp);
            return 1;
                }
        }
        pclose(fp);
    }
    return 0;
}


static int get_wifi_list(NetBackend backend, WifiNetwork *list, int max_items)
{
    FILE *fp;
    char line[512];
    int count = 0;

    if (backend == NET_BACKEND_NMCLI) {
        /* 高速化のため --rescan no を使う */
        fp = popen("nmcli -t -f IN-USE,SSID,SIGNAL,SECURITY device wifi list --rescan no 2>/dev/null", "r");
        if (!fp)
            return 0;
        while (fgets(line, sizeof(line), fp) && count < max_items) {
            char *in_use = strtok(line, ":");
            char *ssid = strtok(NULL, ":");
            char *sig = strtok(NULL, ":");
            char *sec = strtok(NULL, ":\n");

            if (!ssid || ssid[0] == '\0')
                continue;

            list[count].in_use = (in_use && strcmp(in_use, "*") == 0);
            snprintf(list[count].ssid, sizeof(list[count].ssid), "%s", ssid);
            list[count].signal = sig ? atoi(sig) : -1;
            list[count].secured = (sec && sec[0] != '\0');
            count++;
        }
        pclose(fp);
    } else if (backend == NET_BACKEND_IWCTL) {
        /* wlan0 固定の例（必要に応じて iwctl device list から取得） */
        fp = popen("iwctl station wlan0 get-networks 2>/dev/null", "r");
        if (!fp)
            return 0;
        while (fgets(line, sizeof(line), fp) && count < max_items) {
            /* ヘッダ行・空行を簡易スキップ */
            if (strstr(line, "Available networks") || strstr(line, "----") || strlen(line) < 5)
                continue;
            list[count].in_use = (strchr(line, '>') != NULL);
            list[count].signal = -1;
            list[count].secured = (strstr(line, "psk") != NULL);
            /* 実際にはANSIカラー除去＋SSID切り出しを後で整える */
            snprintf(list[count].ssid, sizeof(list[count].ssid), "%.32s", line);
            count++;
        }
        pclose(fp);
    }
    return count;
}

/* Ethernet 切断コールバック */
static void exec_disconnect_iface(WMenu *menu, WMenuEntry *entry)
{
    const char *iface = (const char *) entry->clientdata;
    char cmd[256];

    (void) menu;
    if (!iface || iface[0] == '\0')
        return;

    snprintf(cmd, sizeof(cmd), "nmcli device disconnect '%s' &", iface);
    run_net_cmd(cmd);
}

/* Wi-Fi 接続コールバック（保存済みならそのまま接続、未保存なら必要に応じてエラー通知） */
static void exec_connect_wifi(WMenu *menu, WMenuEntry *entry)
{
    const char *ssid = (const char *) entry->clientdata;
    WScreen *scr = menu->frame->screen_ptr;
    char cmd[1024];
    char *password = NULL;

    if (!ssid || ssid[0] == '\0')
        return;

    /* まずは保存済みプロファイル／オープンネットワークとして接続を試みる */
    snprintf(cmd, sizeof(cmd), "nmcli device wifi connect '%s'", ssid);
    if (run_net_cmd(cmd) == 0)
        return;

    /* 失敗した場合、パスワード入力ダイアログを表示して再試行 */
    if (wInputDialog(scr,
        "Wi-Fi Password",
        "Enter password for selected network:",
        &password) == WAPRDefault) {
        if (password && password[0] != '\0') {
            snprintf(cmd, sizeof(cmd),
                     "nmcli device wifi connect '%s' password '%s'",
                     ssid, password);
            if (run_net_cmd(cmd) != 0) {
                wMessageDialog(scr,
                               "Wi-Fi Connection Failed",
                               "Could not connect. Please check the password and try again.",
                               "OK", NULL, NULL);
            }
        }
        if (password)
            wfree(password);
        }
}

/* Wi-Fi 再スキャンコールバック */
static void exec_rescan_wifi(WMenu *menu, WMenuEntry *entry)
{
    (void) menu;
    (void) entry;
    run_net_cmd("nmcli device wifi rescan &");
}

/* Network メニューを現在の接続状態で毎回動的に生成する */
static WMenu *create_network_menu(WScreen *scr)
{
    WMenu *menu;
    NetBackend backend;
    char eth_iface[64];
    char wifi_iface[64];   /* ← 追加 */
    WifiNetwork list[MAX_WIFI_LIST];
    int wifi_count = 0;
    int i;

    menu = wMenuCreate(scr, "Network", False);
    if (!menu)
        return NULL;

    backend = detect_net_backend();
    if (backend == NET_BACKEND_NONE) {
        wMenuAddCallback(menu, "No network backend (nmcli/iwctl)", NULL, NULL);
        wMenuRealize(menu);
        return menu;
    }

    /* 1. Ethernet が接続されている場合 */
    if (get_ethernet_status(backend, eth_iface, sizeof(eth_iface))) {
        char label[128];
        char *iface_copy = wstrdup(eth_iface);

        snprintf(label, sizeof(label), "Disconnect Ethernet (%s)", eth_iface);
        wMenuAddCallback(menu, label, exec_disconnect_iface, iface_copy);
    }

    /* 2. Wi-Fi が接続されている場合（ここを追加） */
    if (get_wifi_status(backend, wifi_iface, sizeof(wifi_iface))) {
        char label[128];
        char *iface_copy = wstrdup(wifi_iface);

        snprintf(label, sizeof(label), "Disconnect Wi-Fi (%s)", wifi_iface);
        wMenuAddCallback(menu, label, exec_disconnect_iface, iface_copy);
    }

    /* 3. Wi-Fi 一覧取得 */
    wifi_count = get_wifi_list(backend, list, MAX_WIFI_LIST);
    if (wifi_count > 0) {
        wMenuAddCallback(menu, "--- Wi-Fi Networks ---", NULL, NULL);

        for (i = 0; i < wifi_count; i++) {
            char label[192];
            char *ssid_copy = wstrdup(list[i].ssid);
            const char *mark = list[i].in_use ? "* " : "  ";
            const char *lock = list[i].secured ? " [Lock]" : "";

            if (list[i].signal >= 0) {
                snprintf(label, sizeof(label), "%s%s (%d%%)%s",
                         mark, list[i].ssid, list[i].signal, lock);
            } else {
                snprintf(label, sizeof(label), "%s%s%s",
                         mark, list[i].ssid, lock);
            }

            wMenuAddCallback(menu, label, exec_connect_wifi, ssid_copy);
        }

        wMenuAddCallback(menu, "Rescan Wi-Fi", exec_rescan_wifi, NULL);
    } else {
        wMenuAddCallback(menu, "No Wi-Fi networks found", NULL, NULL);
    }

    wMenuRealize(menu);
    return menu;
}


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

    /* Power Settings の左隣：Network ボタン */
    {
        const char *net_label = "Network";
        int net_w = WMWidthOfString(font, net_label, strlen(net_label));

        bar->net_btn_width = net_w + 16;
        bar->net_btn_x = bar->power_btn_x - bar->net_btn_width - 8;

        WMDrawString(scr->wmscreen, win, scr->black, font,
                     bar->net_btn_x + 8, text_y, net_label, strlen(net_label));
    }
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
        /* 右：Power Settings ボタン */
        if (event->xbutton.x >= bar->power_btn_x &&
            event->xbutton.x <= bar->power_btn_x + bar->power_btn_width) {
            int menu_x, menu_y;

        if (!bar->power_menu)
            bar->power_menu = create_power_menu(scr);

            if (bar->power_menu) {
                if (bar->power_menu->flags.mapped) {
                    wMenuUnmap(bar->power_menu);
                } else {
                    if (bar->net_menu && bar->net_menu->flags.mapped)
                        wMenuUnmap(bar->net_menu);

                    menu_x = event->xbutton.x_root - event->xbutton.x + bar->power_btn_x;
                    menu_y = event->xbutton.y_root - event->xbutton.y + bar->core->height;
                    wMenuMapAt(bar->power_menu, menu_x, menu_y, False);
                }
            }
            }
            /* Power Settings の左隣：Network ボタン */
            else if (event->xbutton.x >= bar->net_btn_x &&
                event->xbutton.x <= bar->net_btn_x + bar->net_btn_width) {
                int menu_x, menu_y;

            if (bar->power_menu && bar->power_menu->flags.mapped)
                wMenuUnmap(bar->power_menu);

                /* 毎回最新状態でメニューを作り直す */
                if (bar->net_menu) {
                    int was_mapped = bar->net_menu->flags.mapped;
                    wMenuDestroy(bar->net_menu, True);
                    bar->net_menu = NULL;
                    if (was_mapped)
                        return;
                }

                bar->net_menu = create_network_menu(scr);
                if (bar->net_menu) {
                    int menu_w = bar->net_menu->frame->core->width;

                    menu_x = event->xbutton.x_root - event->xbutton.x + bar->net_btn_x;
                    if (menu_x + menu_w > scr->scr_width)
                        menu_x = scr->scr_width - menu_w;
                    if (menu_x < 0)
                        menu_x = 0;

                    menu_y = event->xbutton.y_root - event->xbutton.y + bar->core->height;
                    wMenuMapAt(bar->net_menu, menu_x, menu_y, False);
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
    if (bar->net_menu) {
        wMenuDestroy(bar->net_menu, True);
        bar->net_menu = NULL;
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
