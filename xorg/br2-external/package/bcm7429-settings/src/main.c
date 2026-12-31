/*
 * bcm7429-settings - Native GTK3 System Settings for BCM7429 Linux Desktop
 *
 * SPDX-License-Identifier: MIT
 *
 * Features:
 *   - Display: Live RandR 1.2 resolution switching (1080p60 <-> 720p60) with
 *     15-second safety revert dialog & boot persistence, UI scaling (DPI),
 *     Dark Mode toggle, LXAppearance launcher, Desktop Autostart, and WM choice
 *   - Network: Live interface info, Hostname, and DHCP / Static IP config
 *   - Date & Time: Live clock, POSIX TZ timezone selector, chrony NTP sync,
 *     and manual date/time setting
 *   - Audio & Input: ALSA device info, non-blocking stereo sound test,
 *     alsamixergui launcher, and live XKB keyboard layout via xkbcomp
 *   - System & Power: Hardware/storage/memory info, root password change,
 *     live opkg update log viewer, and Restart Desktop / Reboot / Power Off
 *
 * Headless CLI helpers (no GTK/X11 required for --apply-fb):
 *   bcm7429-settings --apply-fb       Apply saved resolution to /dev/fb0
 *   bcm7429-settings --apply-session  Apply saved DPI & XKB layout in X11
 */

#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <gtk/gtk.h>

#define SETTINGS_CONF_PATH     "/etc/bcm7429-settings.conf"
#define AUTOSTART_FLAG_PATH    "/etc/bcm7429-desktop.autostart"
#define TZ_FILE_PATH           "/etc/TZ"
#define TZ_PROFILE_PATH        "/etc/profile.d/tz.sh"
#define HOSTNAME_PATH          "/etc/hostname"
#define INTERFACES_PATH        "/etc/network/interfaces"
#define RESOLV_CONF_PATH       "/etc/resolv.conf"
#define XKB_CONF_PATH          "/etc/X11/xorg.conf.d/20-bcm7429-keyboard.conf"
#define WPA_CONF_PATH          "/etc/wpa_supplicant/wpa_supplicant.conf"

typedef struct {
	const char *label;
	const char *posix_tz;
} TzEntry;

static const TzEntry k_timezones[] = {
	{ "UTC (Coordinated Universal Time)",       "UTC0" },
	{ "Asia/Ho_Chi_Minh (ICT, UTC+7)",          "ICT-7" },
	{ "Asia/Bangkok (ICT, UTC+7)",              "ICT-7" },
	{ "Asia/Singapore / Shanghai (UTC+8)",      "CST-8" },
	{ "Asia/Tokyo (JST, UTC+9)",                "JST-9" },
	{ "Asia/Seoul (KST, UTC+9)",                "KST-9" },
	{ "Asia/Kolkata (IST, UTC+5:30)",           "IST-5:30" },
	{ "Asia/Dubai (GST, UTC+4)",                "GST-4" },
	{ "Europe/London (GMT/BST)",                "GMT0BST,M3.5.0/1,M10.5.0" },
	{ "Europe/Berlin / Paris (CET/CEST)",       "CET-1CEST,M3.5.0,M10.5.0/3" },
	{ "Europe/Athens / Helsinki (EET/EEST)",    "EET-2EEST,M3.5.0/3,M10.5.0/4" },
	{ "Europe/Moscow (MSK, UTC+3)",             "MSK-3" },
	{ "America/New_York (EST/EDT)",             "EST5EDT,M3.2.0,M11.1.0" },
	{ "America/Chicago (CST/CDT)",              "CST6CDT,M3.2.0,M11.1.0" },
	{ "America/Denver (MST/MDT)",               "MST7MDT,M3.2.0,M11.1.0" },
	{ "America/Los_Angeles (PST/PDT)",          "PST8PDT,M3.2.0,M11.1.0" },
	{ "America/Sao_Paulo (BRT, UTC-3)",         "BRT3" },
	{ "Australia/Sydney (AEST/AEDT)",           "AEST-10AEDT,M10.1.0,M4.1.0/3" },
	{ "Pacific/Auckland (NZST/NZDT)",           "NZST-12NZDT,M9.5.0,M4.1.0/3" },
};

typedef struct {
	const char *code;
	const char *label;
} KbLayoutEntry;

static const KbLayoutEntry k_kb_layouts[] = {
	{ "us", "English (US)" },
	{ "gb", "English (UK)" },
	{ "vn", "Vietnamese (VN)" },
	{ "de", "German (DE)" },
	{ "fr", "French (FR)" },
	{ "es", "Spanish (ES)" },
	{ "it", "Italian (IT)" },
	{ "pt", "Portuguese (PT)" },
	{ "ru", "Russian (RU)" },
	{ "jp", "Japanese (JP)" },
	{ "kr", "Korean (KR)" },
};

typedef struct {
	int dpi;
	int font_pt;
	int panel_h;
	const char *label;
} DpiPreset;

static const DpiPreset k_dpi_presets[] = {
	{  96, 10, 30, "100% (96 DPI — Standard)" },
	{ 120, 12, 36, "125% (120 DPI — TV Medium)" },
	{ 144, 14, 42, "150% (144 DPI — TV Large)" },
};

typedef struct {
	GtkWidget *window;
	GtkWidget *status_label;
	guint status_clear_id;

	/* Display page */
	GtkWidget *res_combo;
	GtkWidget *dpi_combo;
	GtkWidget *dark_switch;
	GtkWidget *autostart_switch;
	GtkWidget *wm_combo;
	char active_output[64];
	char current_res[32];

	/* Network page */
	GtkWidget *net_status_label;
	GtkWidget *hostname_entry;
	GtkWidget *net_mode_combo;
	GtkWidget *ip_entry;
	GtkWidget *mask_entry;
	GtkWidget *gw_entry;
	GtkWidget *dns_entry;

	/* Wi-Fi page (shown only when a wireless interface exists) */
	GtkWidget *main_stack;
	GtkWidget *wifi_page_sw;
	GtkWidget *wifi_iface_combo;
	GtkWidget *wifi_enable_switch;
	GtkWidget *wifi_auto_switch;
	GtkWidget *wifi_status_label;
	GtkWidget *wifi_tools_banner;
	GtkWidget *wifi_controls_box;
	GtkWidget *wifi_scan_btn;
	GtkWidget *wifi_connect_btn;
	GtkWidget *wifi_disconnect_btn;
	GtkWidget *wifi_forget_btn;
	GtkWidget *wifi_tree;
	GtkListStore *wifi_store;
	char wifi_iface[32];
	char wifi_ifaces_sig[128];
	char wifi_connected_ssid[128];
	gboolean wifi_scanning;
	gboolean wifi_updating_ui;
	GPid wifi_scan_pid;
	GIOChannel *wifi_scan_chan;
	GString *wifi_scan_buf;
	guint wifi_scan_io_id;
	guint wifi_scan_watch_id;
	guint wifi_conn_poll_id;
	guint wifi_hotplug_id;
	int wifi_conn_ticks;
	char wifi_target_ssid[128];
	gboolean wifi_dhcp_started;

	/* Date & Time page */
	GtkWidget *clock_label;
	GtkWidget *date_label;
	GtkWidget *tz_combo;
	GtkWidget *tz_custom_entry;
	GtkWidget *ntp_status_label;
	GtkWidget *manual_dt_entry;

	/* Audio & Input page */
	GtkWidget *audio_info_label;
	GtkWidget *audio_status_label;
	GtkWidget *audio_test_btn;
	GtkWidget *kb_combo;

	/* System page */
	GtkWidget *sys_kernel_val;
	GtkWidget *sys_cpu_val;
	GtkWidget *sys_mem_val;
	GtkWidget *sys_disk_val;
	GtkWidget *sys_uptime_val;
	GtkWidget *sys_ip_val;

	/* Active GLib source IDs cleaned up on exit */
	guint clock_timer_id;
	guint net_refresh_id;
	guint audio_watch_id;
} AppState;

/* ==================== Generic Config & System Helpers ==================== */

static void trim_whitespace(char *s)
{
	char *p = s;
	size_t len;

	while (*p && isspace((unsigned char)*p))
		p++;
	if (p != s)
		memmove(s, p, strlen(p) + 1);
	len = strlen(s);
	while (len > 0 && isspace((unsigned char)s[len - 1]))
		s[--len] = '\0';
}

static const char *get_home_dir(void)
{
	const char *h = getenv("HOME");
	return (h && h[0]) ? h : "/root";
}

static void ensure_parent_dir(const char *path)
{
	char *dir = g_path_get_dirname(path);
	if (dir) {
		g_mkdir_with_parents(dir, 0755);
		g_free(dir);
	}
}

static gboolean read_text_file(const char *path, char *buf, size_t bufsz)
{
	FILE *f = fopen(path, "r");
	size_t n;

	if (!f || bufsz == 0)
		return FALSE;
	n = fread(buf, 1, bufsz - 1, f);
	buf[n] = '\0';
	fclose(f);
	return TRUE;
}

static gboolean write_text_file(const char *path, const char *content, mode_t mode)
{
	FILE *f;
	size_t len;

	ensure_parent_dir(path);
	f = fopen(path, "w");
	if (!f)
		return FALSE;
	len = strlen(content);
	if (len > 0 && fwrite(content, 1, len, f) != len) {
		fclose(f);
		return FALSE;
	}
	fclose(f);
	chmod(path, mode);
	return TRUE;
}

static gboolean conf_get_value(const char *key, char *out, size_t outsz)
{
	FILE *f = fopen(SETTINGS_CONF_PATH, "r");
	char line[256];
	size_t klen = strlen(key);

	if (!f)
		return FALSE;

	while (fgets(line, sizeof(line), f)) {
		trim_whitespace(line);
		if (line[0] == '#' || line[0] == '\0')
			continue;
		if (strncmp(line, key, klen) == 0 && line[klen] == '=') {
			char *val = line + klen + 1;
			trim_whitespace(val);
			/* Strip optional surrounding quotes */
			size_t vlen = strlen(val);
			if (vlen >= 2 && ((val[0] == '"' && val[vlen - 1] == '"') ||
					  (val[0] == '\'' && val[vlen - 1] == '\''))) {
				val[vlen - 1] = '\0';
				val++;
			}
			snprintf(out, outsz, "%s", val);
			fclose(f);
			return TRUE;
		}
	}
	fclose(f);
	return FALSE;
}

static void append_conf_kv(GString *out, const char *key, const char *val)
{
	if (strpbrk(val, " \t'\""))
		g_string_append_printf(out, "%s=\"%s\"\n", key, val);
	else
		g_string_append_printf(out, "%s=%s\n", key, val);
}

static gboolean conf_set_value(const char *key, const char *val)
{
	GString *out = g_string_new("");
	FILE *f = fopen(SETTINGS_CONF_PATH, "r");
	char line[256];
	size_t klen = strlen(key);
	gboolean replaced = FALSE;

	if (f) {
		while (fgets(line, sizeof(line), f)) {
			char check[256];
			snprintf(check, sizeof(check), "%s", line);
			trim_whitespace(check);
			if (strncmp(check, key, klen) == 0 && check[klen] == '=') {
				append_conf_kv(out, key, val);
				replaced = TRUE;
			} else {
				g_string_append(out, line);
			}
		}
		fclose(f);
	} else {
		g_string_append(out, "# BCM7429 persistent desktop & system settings\n");
	}

	if (!replaced)
		append_conf_kv(out, key, val);

	gboolean ok = write_text_file(SETTINGS_CONF_PATH, out->str, 0644);
	g_string_free(out, TRUE);
	return ok;
}

static gboolean run_cmd_capture(const char *const argv[], char **stdout_out,
				int *exit_status_out)
{
	GError *err = NULL;
	char *out = NULL;
	int status = -1;
	gboolean ok = g_spawn_sync(NULL, (char **)argv, NULL,
				   G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
				   NULL, NULL, &out, NULL, &status, &err);
	if (err)
		g_error_free(err);
	if (stdout_out)
		*stdout_out = out;
	else
		g_free(out);
	if (exit_status_out)
		*exit_status_out = ok && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	return ok && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static gboolean apply_fb0_resolution(int w, int h)
{
	struct fb_var_screeninfo var;
	int fd;

	if (!((w == 1920 && h == 1080) || (w == 1280 && h == 720)))
		return FALSE;

	fd = open("/dev/fb0", O_RDWR);
	if (fd < 0)
		return FALSE;

	if (ioctl(fd, FBIOGET_VSCREENINFO, &var) < 0) {
		close(fd);
		return FALSE;
	}

	if ((int)var.xres == w && (int)var.yres == h) {
		close(fd);
		return TRUE;
	}

	var.xres = (uint32_t)w;
	var.yres = (uint32_t)h;
	var.xres_virtual = (uint32_t)w;
	var.xoffset = 0;
	var.yoffset = 0;
	var.bits_per_pixel = 32;
	var.nonstd = 0;
	var.activate = FB_ACTIVATE_NOW;

	int rc = ioctl(fd, FBIOPUT_VSCREENINFO, &var);
	close(fd);
	return rc == 0;
}

static gboolean apply_xkb_layout_live(const char *layout)
{
	const char *dpy = getenv("DISPLAY");
	int pfd[2];
	pid_t pid;
	char map[512];
	int status = 0;

	if (!layout || !layout[0])
		return FALSE;
	for (const char *p = layout; *p; p++) {
		if (!isalnum((unsigned char)*p) && *p != '_' && *p != '-')
			return FALSE;
	}
	if (!dpy || !dpy[0])
		dpy = ":0";

	snprintf(map, sizeof(map),
		 "xkb_keymap {\n"
		 "  xkb_keycodes  { include \"evdev+aliases(qwerty)\" };\n"
		 "  xkb_types     { include \"complete\" };\n"
		 "  xkb_compat    { include \"complete\" };\n"
		 "  xkb_symbols   { include \"pc+%s+inet(evdev)\" };\n"
		 "};\n",
		 layout);

	if (pipe(pfd) < 0)
		return FALSE;

	pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		return FALSE;
	}
	if (pid == 0) {
		int devnull = open("/dev/null", O_WRONLY);
		dup2(pfd[0], STDIN_FILENO);
		if (devnull >= 0) {
			dup2(devnull, STDOUT_FILENO);
			dup2(devnull, STDERR_FILENO);
			close(devnull);
		}
		close(pfd[0]);
		close(pfd[1]);
		execlp("xkbcomp", "xkbcomp", "-", dpy, (char *)NULL);
		_exit(127);
	}

	close(pfd[0]);
	size_t len = strlen(map);
	ssize_t wr = write(pfd[1], map, len);
	(void)wr;
	close(pfd[1]);

	if (waitpid(pid, &status, 0) < 0)
		return FALSE;
	return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static gboolean write_xkb_xorg_conf(const char *layout)
{
	char buf[512];
	snprintf(buf, sizeof(buf),
		 "Section \"InputClass\"\n"
		 "    Identifier \"BCM7429 Keyboard Layout\"\n"
		 "    MatchIsKeyboard \"on\"\n"
		 "    Option \"XkbLayout\" \"%s\"\n"
		 "EndSection\n",
		 layout);
	return write_text_file(XKB_CONF_PATH, buf, 0644);
}

static gboolean write_xresources_dpi(int dpi)
{
	char path[256];
	GString *out = g_string_new("");
	FILE *f;
	char line[256];
	gboolean replaced = FALSE;

	snprintf(path, sizeof(path), "%s/.Xresources", get_home_dir());
	f = fopen(path, "r");
	if (f) {
		while (fgets(line, sizeof(line), f)) {
			if (g_str_has_prefix(line, "Xft.dpi:")) {
				g_string_append_printf(out, "Xft.dpi: %d\n", dpi);
				replaced = TRUE;
			} else {
				g_string_append(out, line);
			}
		}
		fclose(f);
	}
	if (!replaced)
		g_string_append_printf(out, "Xft.dpi: %d\n", dpi);

	gboolean ok = write_text_file(path, out->str, 0644);
	g_string_free(out, TRUE);

	if (ok) {
		const char *argv[] = { "xrdb", "-merge", path, NULL };
		run_cmd_capture(argv, NULL, NULL);
	}
	return ok;
}

static gboolean update_ini_key(const char *path, const char *section,
			       const char *key, const char *val)
{
	GKeyFile *kf = g_key_file_new();
	g_key_file_load_from_file(kf, path, G_KEY_FILE_KEEP_COMMENTS, NULL);
	g_key_file_set_string(kf, section, key, val);

	gsize len = 0;
	char *data = g_key_file_to_data(kf, &len, NULL);
	gboolean ok = FALSE;
	if (data) {
		ok = write_text_file(path, data, 0644);
		g_free(data);
	}
	g_key_file_free(kf);
	return ok;
}

static void update_lxpanel_scale(int height, int fontsize)
{
	char path[256];
	GString *out = g_string_new("");
	FILE *f;
	char line[256];
	gboolean in_global = FALSE;

	snprintf(path, sizeof(path), "%s/.config/lxpanel/bcm7429/panels/panel",
		 get_home_dir());
	f = fopen(path, "r");
	if (!f) {
		g_string_free(out, TRUE);
		return;
	}

	while (fgets(line, sizeof(line), f)) {
		char trimmed[256];
		snprintf(trimmed, sizeof(trimmed), "%s", line);
		trim_whitespace(trimmed);
		if (strcmp(trimmed, "Global {") == 0) {
			in_global = TRUE;
			g_string_append(out, line);
		} else if (in_global && strcmp(trimmed, "}") == 0) {
			in_global = FALSE;
			g_string_append(out, line);
		} else if (in_global && g_str_has_prefix(trimmed, "height=")) {
			g_string_append_printf(out, "    height=%d\n", height);
		} else if (in_global && g_str_has_prefix(trimmed, "iconsize=")) {
			g_string_append_printf(out, "    iconsize=%d\n", height - 8);
		} else if (in_global && g_str_has_prefix(trimmed, "fontsize=")) {
			g_string_append_printf(out, "    fontsize=%d\n", fontsize);
		} else {
			g_string_append(out, line);
		}
	}
	fclose(f);
	write_text_file(path, out->str, 0644);
	g_string_free(out, TRUE);
}

static void reload_lxpanel_with_tz(gboolean force_respawn)
{
	if (!force_respawn) {
		const char *restart_argv[] = { "lxpanelctl", "restart", NULL };
		if (run_cmd_capture(restart_argv, NULL, NULL))
			return;
	}
	const char *kill_argv[] = { "killall", "lxpanel", NULL };
	run_cmd_capture(kill_argv, NULL, NULL);
	const char *start_argv[] = { "lxpanel", "--profile", "bcm7429", NULL };
	g_spawn_async(NULL, (char **)start_argv, NULL,
		      G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
		      G_SPAWN_STDERR_TO_DEV_NULL,
		      NULL, NULL, NULL, NULL);
}

/* ==================== Status Toast & Dialog Helpers ==================== */

static gboolean clear_status_cb(gpointer data)
{
	AppState *app = data;
	gtk_label_set_text(GTK_LABEL(app->status_label), "");
	app->status_clear_id = 0;
	return G_SOURCE_REMOVE;
}

static void set_status(AppState *app, const char *msg)
{
	if (app->status_clear_id) {
		g_source_remove(app->status_clear_id);
		app->status_clear_id = 0;
	}
	gtk_label_set_text(GTK_LABEL(app->status_label), msg);
	app->status_clear_id = g_timeout_add_seconds(6, clear_status_cb, app);
}

static void show_error_dialog(GtkWidget *parent, const char *title, const char *msg)
{
	GtkWidget *dlg = gtk_message_dialog_new(GTK_WINDOW(parent),
						GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
						GTK_MESSAGE_ERROR, GTK_BUTTONS_OK,
						"%s", title);
	gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg), "%s", msg);
	gtk_dialog_run(GTK_DIALOG(dlg));
	gtk_widget_destroy(dlg);
}

static gboolean show_confirm_dialog(GtkWidget *parent, const char *title, const char *msg)
{
	GtkWidget *dlg = gtk_message_dialog_new(GTK_WINDOW(parent),
						GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
						GTK_MESSAGE_QUESTION, GTK_BUTTONS_OK_CANCEL,
						"%s", title);
	gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg), "%s", msg);
	int resp = gtk_dialog_run(GTK_DIALOG(dlg));
	gtk_widget_destroy(dlg);
	return resp == GTK_RESPONSE_OK;
}

static GtkWidget *make_section_title(const char *text)
{
	GtkWidget *lbl = gtk_label_new(NULL);
	char *markup = g_markup_printf_escaped("<span weight='bold' size='large'>%s</span>", text);
	gtk_label_set_markup(GTK_LABEL(lbl), markup);
	g_free(markup);
	gtk_widget_set_halign(lbl, GTK_ALIGN_START);
	gtk_widget_set_margin_top(lbl, 6);
	gtk_widget_set_margin_bottom(lbl, 4);
	return lbl;
}

static GtkWidget *make_card_box(void)
{
	GtkWidget *frame = gtk_frame_new(NULL);
	gtk_frame_set_shadow_type(GTK_FRAME(frame), GTK_SHADOW_IN);
	gtk_style_context_add_class(gtk_widget_get_style_context(frame), "settings-card");
	return frame;
}

static GtkWidget *make_row_label(const char *text)
{
	GtkWidget *lbl = gtk_label_new(text);
	gtk_widget_set_halign(lbl, GTK_ALIGN_START);
	gtk_widget_set_hexpand(lbl, FALSE);
	return lbl;
}

/* ==================== Page 1: Display ==================== */

static void query_xrandr_modes(AppState *app)
{
	const char *argv[] = { "xrandr", "--query", NULL };
	char *out = NULL;
	int active_idx = 0;
	int count = 0;

	gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(app->res_combo));
	snprintf(app->active_output, sizeof(app->active_output), "HDMI-1");
	app->current_res[0] = '\0';

	if (run_cmd_capture(argv, &out, NULL) && out) {
		char **lines = g_strsplit(out, "\n", -1);
		for (int i = 0; lines && lines[i]; i++) {
			char *ln = lines[i];
			if (strstr(ln, " connected")) {
				char name[64];
				if (sscanf(ln, "%63s", name) == 1)
					snprintf(app->active_output,
						 sizeof(app->active_output), "%s", name);
			} else if (ln[0] == ' ' && strstr(ln, "x")) {
				char mode[32];
				if (sscanf(ln, " %31s", mode) == 1 && strchr(mode, 'x')) {
					char label[64];
					if (strcmp(mode, "1920x1080") == 0)
						snprintf(label, sizeof(label), "1920x1080 (Full HD 1080p60)");
					else if (strcmp(mode, "1280x720") == 0)
						snprintf(label, sizeof(label), "1280x720 (HD 720p60)");
					else
						snprintf(label, sizeof(label), "%s", mode);

					gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->res_combo),
								  mode, label);
					if (strchr(ln, '*')) {
						active_idx = count;
						snprintf(app->current_res,
							 sizeof(app->current_res), "%s", mode);
					}
					count++;
				}
			}
		}
		g_strfreev(lines);
	}
	g_free(out);

	if (count == 0) {
		gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->res_combo),
					  "1920x1080", "1920x1080 (Full HD 1080p60)");
		gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->res_combo),
					  "1280x720", "1280x720 (HD 720p60)");
		snprintf(app->current_res, sizeof(app->current_res), "1920x1080");
	}
	gtk_combo_box_set_active(GTK_COMBO_BOX(app->res_combo), active_idx);
}

static gboolean apply_xrandr_mode(AppState *app, const char *mode)
{
	const char *argv[] = {
		"xrandr", "--output", app->active_output, "--mode", mode, NULL
	};
	if (run_cmd_capture(argv, NULL, NULL))
		return TRUE;

	const char *fallback[] = { "xrandr", "-s", mode, NULL };
	return run_cmd_capture(fallback, NULL, NULL);
}

typedef struct {
	GtkWidget *dialog;
	int seconds_left;
	char prev_res[32];
	char new_res[32];
} RevertPrompt;

static gboolean revert_countdown_cb(gpointer data)
{
	RevertPrompt *rp = data;
	rp->seconds_left--;
	if (rp->seconds_left <= 0) {
		gtk_dialog_response(GTK_DIALOG(rp->dialog), GTK_RESPONSE_CANCEL);
		return G_SOURCE_REMOVE;
	}
	gtk_message_dialog_format_secondary_text(
		GTK_MESSAGE_DIALOG(rp->dialog),
		"Resolution changed to %s.\nReverting to %s in %d seconds...",
		rp->new_res, rp->prev_res, rp->seconds_left);
	return G_SOURCE_CONTINUE;
}

static void on_apply_resolution(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	const char *new_res = gtk_combo_box_get_active_id(GTK_COMBO_BOX(app->res_combo));

	if (!new_res || !new_res[0])
		return;
	if (strcmp(new_res, app->current_res) == 0) {
		conf_set_value("RESOLUTION", new_res);
		set_status(app, "Resolution is already active (saved for boot).");
		return;
	}

	char prev_res[32];
	snprintf(prev_res, sizeof(prev_res), "%s",
		 app->current_res[0] ? app->current_res : "1920x1080");

	if (!apply_xrandr_mode(app, new_res)) {
		show_error_dialog(app->window, "Failed to switch resolution",
				  "xrandr could not set the requested display mode.\n"
				  "Ensure xf86-video-bcm7429 0.3.0+ is active.");
		return;
	}

	/* Safety confirmation dialog with 15-second automatic revert */
	RevertPrompt rp;
	rp.seconds_left = 15;
	snprintf(rp.prev_res, sizeof(rp.prev_res), "%s", prev_res);
	snprintf(rp.new_res, sizeof(rp.new_res), "%s", new_res);

	rp.dialog = gtk_message_dialog_new(
		GTK_WINDOW(app->window),
		GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
		GTK_MESSAGE_QUESTION,
		GTK_BUTTONS_NONE,
		"Keep these display settings?");
	gtk_message_dialog_format_secondary_text(
		GTK_MESSAGE_DIALOG(rp.dialog),
		"Resolution changed to %s.\nReverting to %s in %d seconds...",
		rp.new_res, rp.prev_res, rp.seconds_left);
	gtk_dialog_add_button(GTK_DIALOG(rp.dialog), "Revert", GTK_RESPONSE_CANCEL);
	gtk_dialog_add_button(GTK_DIALOG(rp.dialog), "Keep Changes", GTK_RESPONSE_ACCEPT);
	gtk_dialog_set_default_response(GTK_DIALOG(rp.dialog), GTK_RESPONSE_CANCEL);

	guint timer_id = g_timeout_add_seconds(1, revert_countdown_cb, &rp);
	int resp = gtk_dialog_run(GTK_DIALOG(rp.dialog));
	if (rp.seconds_left > 0)
		g_source_remove(timer_id);
	gtk_widget_destroy(rp.dialog);

	if (resp == GTK_RESPONSE_ACCEPT) {
		snprintf(app->current_res, sizeof(app->current_res), "%s", new_res);
		conf_set_value("RESOLUTION", new_res);
		char msg[128];
		snprintf(msg, sizeof(msg), "Display resolution set to %s and saved.", new_res);
		set_status(app, msg);
	} else {
		apply_xrandr_mode(app, prev_res);
		gtk_combo_box_set_active_id(GTK_COMBO_BOX(app->res_combo), prev_res);
		set_status(app, "Reverted to previous display resolution.");
	}
}

static void on_apply_dpi(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	int idx = gtk_combo_box_get_active(GTK_COMBO_BOX(app->dpi_combo));
	if (idx < 0 || idx >= (int)G_N_ELEMENTS(k_dpi_presets))
		idx = 0;

	const DpiPreset *p = &k_dpi_presets[idx];
	char dpi_str[16], font_str[64], gtk_ini[256];

	snprintf(dpi_str, sizeof(dpi_str), "%d", p->dpi);
	snprintf(font_str, sizeof(font_str), "DejaVu Sans %d", p->font_pt);
	snprintf(gtk_ini, sizeof(gtk_ini), "%s/.config/gtk-3.0/settings.ini", get_home_dir());

	write_xresources_dpi(p->dpi);
	update_ini_key(gtk_ini, "Settings", "gtk-font-name", font_str);
	update_lxpanel_scale(p->panel_h, p->font_pt);
	conf_set_value("DPI", dpi_str);

	g_object_set(gtk_settings_get_default(), "gtk-font-name", font_str, NULL);
	reload_lxpanel_with_tz(FALSE);

	char msg[128];
	snprintf(msg, sizeof(msg), "UI scaling set to %d DPI (panel reloaded; reopen apps for full effect).", p->dpi);
	set_status(app, msg);
}

static gboolean on_dark_switch_set(GtkSwitch *sw, gboolean state, gpointer data)
{
	AppState *app = data;
	char gtk_ini[256];

	snprintf(gtk_ini, sizeof(gtk_ini), "%s/.config/gtk-3.0/settings.ini", get_home_dir());
	update_ini_key(gtk_ini, "Settings", "gtk-application-prefer-dark-theme",
		       state ? "1" : "0");
	g_object_set(gtk_settings_get_default(),
		     "gtk-application-prefer-dark-theme", state, NULL);
	set_status(app, state ? "Dark theme enabled." : "Light theme enabled.");
	return FALSE;
}

static void on_open_lxappearance(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	const char *argv[] = { "lxappearance", NULL };
	if (!g_spawn_async(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH,
			   NULL, NULL, NULL, NULL)) {
		show_error_dialog(app->window, "LXAppearance not found",
				  "Could not launch lxappearance.");
	}
}

static gboolean on_autostart_switch_set(GtkSwitch *sw, gboolean state, gpointer data)
{
	AppState *app = data;
	if (state) {
		write_text_file(AUTOSTART_FLAG_PATH, "enabled\n", 0644);
		set_status(app, "Desktop will start automatically at boot.");
	} else {
		unlink(AUTOSTART_FLAG_PATH);
		set_status(app, "Desktop autostart disabled (console login at boot).");
	}
	return FALSE;
}

static void on_wm_changed(GtkComboBox *cb, gpointer data)
{
	AppState *app = data;
	const char *wm = gtk_combo_box_get_active_id(cb);
	if (wm && wm[0]) {
		conf_set_value("WM", wm);
		char msg[128];
		snprintf(msg, sizeof(msg), "Default Window Manager set to %s (takes effect on desktop restart).", wm);
		set_status(app, msg);
	}
}

static GtkWidget *build_display_page(AppState *app)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	gtk_container_set_border_width(GTK_CONTAINER(box), 16);

	/* Card 1: HDMI Resolution & Scaling */
	gtk_box_pack_start(GTK_BOX(box), make_section_title("Display & Scaling"), FALSE, FALSE, 0);
	GtkWidget *card1 = make_card_box();
	GtkWidget *g1 = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(g1), 10);
	gtk_grid_set_column_spacing(GTK_GRID(g1), 12);
	gtk_container_set_border_width(GTK_CONTAINER(g1), 14);

	app->res_combo = gtk_combo_box_text_new();
	gtk_widget_set_hexpand(app->res_combo, TRUE);
	query_xrandr_modes(app);

	GtkWidget *apply_res_btn = gtk_button_new_with_label("Apply");
	gtk_style_context_add_class(gtk_widget_get_style_context(apply_res_btn), "suggested-action");
	g_signal_connect(apply_res_btn, "clicked", G_CALLBACK(on_apply_resolution), app);

	gtk_grid_attach(GTK_GRID(g1), make_row_label("HDMI Resolution"), 0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(g1), app->res_combo, 1, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(g1), apply_res_btn, 2, 0, 1, 1);

	app->dpi_combo = gtk_combo_box_text_new();
	gtk_widget_set_hexpand(app->dpi_combo, TRUE);
	int saved_dpi = 96;
	char dpi_buf[32];
	if (conf_get_value("DPI", dpi_buf, sizeof(dpi_buf)))
		saved_dpi = atoi(dpi_buf);
	int dpi_idx = 0;
	for (int i = 0; i < (int)G_N_ELEMENTS(k_dpi_presets); i++) {
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->dpi_combo),
					       k_dpi_presets[i].label);
		if (k_dpi_presets[i].dpi == saved_dpi)
			dpi_idx = i;
	}
	gtk_combo_box_set_active(GTK_COMBO_BOX(app->dpi_combo), dpi_idx);

	GtkWidget *apply_dpi_btn = gtk_button_new_with_label("Apply");
	g_signal_connect(apply_dpi_btn, "clicked", G_CALLBACK(on_apply_dpi), app);

	gtk_grid_attach(GTK_GRID(g1), make_row_label("UI / Font Scale"), 0, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(g1), app->dpi_combo, 1, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(g1), apply_dpi_btn, 2, 1, 1, 1);

	gtk_container_add(GTK_CONTAINER(card1), g1);
	gtk_box_pack_start(GTK_BOX(box), card1, FALSE, FALSE, 0);

	/* Card 2: Appearance & Session */
	gtk_box_pack_start(GTK_BOX(box), make_section_title("Appearance & Session"), FALSE, FALSE, 0);
	GtkWidget *card2 = make_card_box();
	GtkWidget *g2 = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(g2), 10);
	gtk_grid_set_column_spacing(GTK_GRID(g2), 12);
	gtk_container_set_border_width(GTK_CONTAINER(g2), 14);

	app->dark_switch = gtk_switch_new();
	gtk_widget_set_halign(app->dark_switch, GTK_ALIGN_END);
	gboolean prefer_dark = TRUE;
	g_object_get(gtk_settings_get_default(),
		     "gtk-application-prefer-dark-theme", &prefer_dark, NULL);
	gtk_switch_set_active(GTK_SWITCH(app->dark_switch), prefer_dark);
	g_signal_connect(app->dark_switch, "state-set", G_CALLBACK(on_dark_switch_set), app);

	gtk_grid_attach(GTK_GRID(g2), make_row_label("Prefer Dark Theme"), 0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(g2), app->dark_switch, 1, 0, 1, 1);

	GtkWidget *lxapp_btn = gtk_button_new_with_label("Open Appearance Settings...");
	gtk_widget_set_halign(lxapp_btn, GTK_ALIGN_END);
	g_signal_connect(lxapp_btn, "clicked", G_CALLBACK(on_open_lxappearance), app);
	gtk_grid_attach(GTK_GRID(g2), make_row_label("GTK Themes, Icons & Cursors"), 0, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(g2), lxapp_btn, 1, 1, 1, 1);

	app->autostart_switch = gtk_switch_new();
	gtk_widget_set_halign(app->autostart_switch, GTK_ALIGN_END);
	gtk_switch_set_active(GTK_SWITCH(app->autostart_switch),
			      access(AUTOSTART_FLAG_PATH, F_OK) == 0);
	g_signal_connect(app->autostart_switch, "state-set",
			 G_CALLBACK(on_autostart_switch_set), app);

	gtk_grid_attach(GTK_GRID(g2), make_row_label("Start Desktop Automatically on Boot"), 0, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(g2), app->autostart_switch, 1, 2, 1, 1);

	app->wm_combo = gtk_combo_box_text_new();
	gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->wm_combo), "openbox", "Openbox + LXPanel (Default)");
	gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->wm_combo), "fluxbox", "Fluxbox (Lightweight)");
	char saved_wm[32] = "openbox";
	conf_get_value("WM", saved_wm, sizeof(saved_wm));
	if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(app->wm_combo), saved_wm))
		gtk_combo_box_set_active(GTK_COMBO_BOX(app->wm_combo), 0);
	g_signal_connect(app->wm_combo, "changed", G_CALLBACK(on_wm_changed), app);
	gtk_widget_set_hexpand(app->wm_combo, TRUE);

	gtk_grid_attach(GTK_GRID(g2), make_row_label("Window Manager"), 0, 3, 1, 1);
	gtk_grid_attach(GTK_GRID(g2), app->wm_combo, 1, 3, 1, 1);

	gtk_container_add(GTK_CONTAINER(card2), g2);
	gtk_box_pack_start(GTK_BOX(box), card2, FALSE, FALSE, 0);

	return box;
}

/* ==================== Page 2: Network ==================== */

static void run_shell_log_dialog(AppState *app, const char *title, const char *shell_cmd);
static void wifi_refresh_interfaces_visibility(AppState *app);

static gboolean is_wifi_interface(const char *ifname)
{
	char p1[160], p2[160];
	struct stat st;

	if (!ifname || !ifname[0] || ifname[0] == '.' || strcmp(ifname, "lo") == 0)
		return FALSE;
	snprintf(p1, sizeof(p1), "/sys/class/net/%s/wireless", ifname);
	snprintf(p2, sizeof(p2), "/sys/class/net/%s/phy80211", ifname);
	return (stat(p1, &st) == 0) || (stat(p2, &st) == 0);
}

static GPtrArray *detect_wifi_interfaces(void)
{
	GPtrArray *list = g_ptr_array_new_with_free_func(g_free);
	DIR *d = opendir("/sys/class/net");
	struct dirent *ent;

	if (!d)
		return list;
	while ((ent = readdir(d)) != NULL) {
		if (is_wifi_interface(ent->d_name))
			g_ptr_array_add(list, g_strdup(ent->d_name));
	}
	closedir(d);

	/* Simple deterministic alphabetical sort */
	for (guint i = 0; i < list->len; i++) {
		for (guint j = i + 1; j < list->len; j++) {
			if (strcmp(list->pdata[i], list->pdata[j]) > 0) {
				gpointer tmp = list->pdata[i];
				list->pdata[i] = list->pdata[j];
				list->pdata[j] = tmp;
			}
		}
	}
	return list;
}

static void get_iface_summary(const char *iface, char *ip_out, size_t ipsz,
			      char *mac_out, size_t macsz,
			      char *state_out, size_t stsz)
{
	char *out = NULL;
	char sys_mac[160], sys_state[160];
	const char *argv[] = { "ifconfig", iface, NULL };

	snprintf(ip_out, ipsz, "Not assigned");
	snprintf(mac_out, macsz, "Unknown");
	snprintf(state_out, stsz, "unknown");

	snprintf(sys_mac, sizeof(sys_mac), "/sys/class/net/%s/address", iface);
	snprintf(sys_state, sizeof(sys_state), "/sys/class/net/%s/operstate", iface);
	if (read_text_file(sys_mac, mac_out, macsz))
		trim_whitespace(mac_out);
	if (read_text_file(sys_state, state_out, stsz))
		trim_whitespace(state_out);

	if (run_cmd_capture(argv, &out, NULL) && out) {
		const char *p = strstr(out, "inet addr:");
		if (p) {
			p += 10;
			size_t i = 0;
			while (p[i] && !isspace((unsigned char)p[i]) && i + 1 < ipsz) {
				ip_out[i] = p[i];
				i++;
			}
			ip_out[i] = '\0';
		} else if ((p = strstr(out, "inet ")) != NULL) {
			p += 5;
			while (*p == ' ')
				p++;
			size_t i = 0;
			while (p[i] && !isspace((unsigned char)p[i]) && p[i] != '/' && i + 1 < ipsz) {
				ip_out[i] = p[i];
				i++;
			}
			ip_out[i] = '\0';
		}
	}
	g_free(out);
}

static void get_eth0_summary(char *ip_out, size_t ipsz, char *mac_out, size_t macsz,
			     char *state_out, size_t stsz)
{
	get_iface_summary("eth0", ip_out, ipsz, mac_out, macsz, state_out, stsz);
}

static void refresh_network_status(AppState *app)
{
	char ip[64], mac[64], state[32], dns[256] = "None";
	char resolv[1024];

	get_eth0_summary(ip, sizeof(ip), mac, sizeof(mac), state, sizeof(state));

	if (read_text_file(RESOLV_CONF_PATH, resolv, sizeof(resolv))) {
		GString *ds = g_string_new("");
		char **lines = g_strsplit(resolv, "\n", -1);
		for (int i = 0; lines && lines[i]; i++) {
			char ns[64];
			if (sscanf(lines[i], " nameserver %63s", ns) == 1) {
				if (ds->len > 0)
					g_string_append(ds, ", ");
				g_string_append(ds, ns);
			}
		}
		if (ds->len > 0)
			snprintf(dns, sizeof(dns), "%s", ds->str);
		g_strfreev(lines);
		g_string_free(ds, TRUE);
	}

	GString *summary = g_string_new("");
	g_string_append_printf(summary,
			       "Ethernet: eth0 (%s)   |   IPv4: %s\nMAC: %s   |   DNS: %s",
			       state, ip, mac, dns);

	GPtrArray *wifis = detect_wifi_interfaces();
	for (guint i = 0; i < wifis->len; i++) {
		const char *wif = wifis->pdata[i];
		char wip[64], wmac[64], wstate[32];
		get_iface_summary(wif, wip, sizeof(wip), wmac, sizeof(wmac), wstate, sizeof(wstate));
		g_string_append_printf(summary,
				       "\nWi-Fi: %s (%s)   |   IPv4: %s   |   MAC: %s",
				       wif, wstate, wip, wmac);
	}
	g_ptr_array_free(wifis, TRUE);

	gtk_label_set_text(GTK_LABEL(app->net_status_label), summary->str);
	g_string_free(summary, TRUE);
}

static void update_static_entries_sensitivity(AppState *app)
{
	const char *mode = gtk_combo_box_get_active_id(GTK_COMBO_BOX(app->net_mode_combo));
	gboolean is_static = (mode && strcmp(mode, "static") == 0);

	gtk_widget_set_sensitive(app->ip_entry, is_static);
	gtk_widget_set_sensitive(app->mask_entry, is_static);
	gtk_widget_set_sensitive(app->gw_entry, is_static);
	gtk_widget_set_sensitive(app->dns_entry, is_static);
}

static void load_network_config(AppState *app)
{
	char host[128] = "bcm7429";
	if (read_text_file(HOSTNAME_PATH, host, sizeof(host)))
		trim_whitespace(host);
	gtk_entry_set_text(GTK_ENTRY(app->hostname_entry), host);

	char ifaces[2048];
	gboolean is_static = FALSE;
	char ip[64] = "", mask[64] = "255.255.255.0", gw[64] = "";

	if (read_text_file(INTERFACES_PATH, ifaces, sizeof(ifaces))) {
		char **lines = g_strsplit(ifaces, "\n", -1);
		gboolean in_eth0 = FALSE;
		for (int i = 0; lines && lines[i]; i++) {
			char *ln = lines[i];
			trim_whitespace(ln);
			if (g_str_has_prefix(ln, "iface eth0 inet static")) {
				in_eth0 = TRUE;
				is_static = TRUE;
			} else if (g_str_has_prefix(ln, "iface eth0 inet dhcp")) {
				in_eth0 = TRUE;
				is_static = FALSE;
			} else if (g_str_has_prefix(ln, "iface ")) {
				in_eth0 = FALSE;
			} else if (in_eth0 && is_static) {
				if (g_str_has_prefix(ln, "address "))
					sscanf(ln + 8, "%63s", ip);
				else if (g_str_has_prefix(ln, "netmask "))
					sscanf(ln + 8, "%63s", mask);
				else if (g_str_has_prefix(ln, "gateway "))
					sscanf(ln + 8, "%63s", gw);
			}
		}
		g_strfreev(lines);
	}

	gtk_combo_box_set_active_id(GTK_COMBO_BOX(app->net_mode_combo),
				    is_static ? "static" : "dhcp");
	gtk_entry_set_text(GTK_ENTRY(app->ip_entry), ip);
	gtk_entry_set_text(GTK_ENTRY(app->mask_entry), mask);
	gtk_entry_set_text(GTK_ENTRY(app->gw_entry), gw);

	char saved_dns[128] = "1.1.1.1 8.8.8.8";
	conf_get_value("STATIC_DNS", saved_dns, sizeof(saved_dns));
	gtk_entry_set_text(GTK_ENTRY(app->dns_entry), saved_dns);

	update_static_entries_sensitivity(app);
	refresh_network_status(app);
}

static gboolean is_valid_ipv4(const char *s)
{
	struct in_addr addr;
	return s && inet_pton(AF_INET, s, &addr) == 1;
}

static void on_save_hostname(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	const char *h = gtk_entry_get_text(GTK_ENTRY(app->hostname_entry));

	if (!h || !h[0] || strlen(h) > 63) {
		show_error_dialog(app->window, "Invalid hostname",
				  "Hostname must be 1 to 63 characters long.");
		return;
	}
	for (const char *p = h; *p; p++) {
		if (!isalnum((unsigned char)*p) && *p != '-') {
			show_error_dialog(app->window, "Invalid hostname",
					  "Use only letters, digits, and hyphens (-).");
			return;
		}
	}

	char content[80];
	snprintf(content, sizeof(content), "%s\n", h);
	if (!write_text_file(HOSTNAME_PATH, content, 0644)) {
		show_error_dialog(app->window, "Write failed",
				  "Could not write /etc/hostname.");
		return;
	}
	const char *argv[] = { "hostname", h, NULL };
	run_cmd_capture(argv, NULL, NULL);
	set_status(app, "Hostname updated.");
}

static gboolean net_refresh_later_cb(gpointer data)
{
	AppState *app = data;
	app->net_refresh_id = 0;
	refresh_network_status(app);
	set_status(app, "Network settings applied.");
	return G_SOURCE_REMOVE;
}

static void on_apply_network(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	const char *mode = gtk_combo_box_get_active_id(GTK_COMBO_BOX(app->net_mode_combo));
	gboolean is_static = (mode && strcmp(mode, "static") == 0);
	GString *cfg = g_string_new("auto lo\niface lo inet loopback\n\nauto eth0\n");

	if (is_static) {
		const char *ip = gtk_entry_get_text(GTK_ENTRY(app->ip_entry));
		const char *mask = gtk_entry_get_text(GTK_ENTRY(app->mask_entry));
		const char *gw = gtk_entry_get_text(GTK_ENTRY(app->gw_entry));
		const char *dns = gtk_entry_get_text(GTK_ENTRY(app->dns_entry));

		if (!is_valid_ipv4(ip) || !is_valid_ipv4(mask) ||
		    (gw[0] && !is_valid_ipv4(gw))) {
			g_string_free(cfg, TRUE);
			show_error_dialog(app->window, "Invalid IPv4 settings",
					  "Please enter valid IPv4 addresses (e.g. 192.168.1.50 / 255.255.255.0).");
			return;
		}
		g_string_append(cfg, "iface eth0 inet static\n");
		g_string_append_printf(cfg, "    address %s\n", ip);
		g_string_append_printf(cfg, "    netmask %s\n", mask);
		if (gw[0])
			g_string_append_printf(cfg, "    gateway %s\n", gw);

		if (dns[0]) {
			GString *rc = g_string_new("");
			char **parts = g_strsplit_set(dns, " ,;", -1);
			for (int i = 0; parts && parts[i]; i++) {
				if (is_valid_ipv4(parts[i]))
					g_string_append_printf(rc, "nameserver %s\n", parts[i]);
			}
			g_strfreev(parts);
			if (rc->len > 0) {
				write_text_file(RESOLV_CONF_PATH, rc->str, 0644);
				conf_set_value("STATIC_DNS", dns);
			}
			g_string_free(rc, TRUE);
		}
	} else {
		g_string_append(cfg, "iface eth0 inet dhcp\n");
	}

	if (!show_confirm_dialog(app->window, "Apply network configuration?",
				 "eth0 will restart now. Active SSH or network streams may briefly disconnect.")) {
		g_string_free(cfg, TRUE);
		return;
	}

	if (!write_text_file(INTERFACES_PATH, cfg->str, 0644)) {
		g_string_free(cfg, TRUE);
		show_error_dialog(app->window, "Write failed",
				  "Could not update /etc/network/interfaces.");
		return;
	}
	g_string_free(cfg, TRUE);

	const char *argv[] = { "/bin/sh", "-c", "ifdown eth0 2>/dev/null; ifup eth0", NULL };
	g_spawn_async(NULL, (char **)argv, NULL,
		      G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
		      NULL, NULL, NULL, NULL);
	set_status(app, "Applying network configuration...");
	if (app->net_refresh_id)
		g_source_remove(app->net_refresh_id);
	app->net_refresh_id = g_timeout_add_seconds(3, net_refresh_later_cb, app);
}

static void on_net_mode_changed(GtkComboBox *cb, gpointer data)
{
	(void)cb;
	update_static_entries_sensitivity(data);
}

static void on_net_refresh_clicked(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	(void)btn;
	wifi_refresh_interfaces_visibility(app);
	refresh_network_status(app);
	set_status(app, "Network status refreshed.");
}

static GtkWidget *build_network_page(AppState *app)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	gtk_container_set_border_width(GTK_CONTAINER(box), 16);

	gtk_box_pack_start(GTK_BOX(box), make_section_title("Network Status"), FALSE, FALSE, 0);
	GtkWidget *card0 = make_card_box();
	GtkWidget *h0 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	gtk_container_set_border_width(GTK_CONTAINER(h0), 12);
	app->net_status_label = gtk_label_new("Loading...");
	gtk_widget_set_halign(app->net_status_label, GTK_ALIGN_START);
	gtk_label_set_selectable(GTK_LABEL(app->net_status_label), TRUE);
	GtkWidget *ref_btn = gtk_button_new_with_label("Refresh");
	g_signal_connect(ref_btn, "clicked", G_CALLBACK(on_net_refresh_clicked), app);
	gtk_box_pack_start(GTK_BOX(h0), app->net_status_label, TRUE, TRUE, 0);
	gtk_box_pack_end(GTK_BOX(h0), ref_btn, FALSE, FALSE, 0);
	gtk_container_add(GTK_CONTAINER(card0), h0);
	gtk_box_pack_start(GTK_BOX(box), card0, FALSE, FALSE, 0);

	gtk_box_pack_start(GTK_BOX(box), make_section_title("Hostname & Ethernet (eth0)"), FALSE, FALSE, 0);
	GtkWidget *card1 = make_card_box();
	GtkWidget *g = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(g), 10);
	gtk_grid_set_column_spacing(GTK_GRID(g), 12);
	gtk_container_set_border_width(GTK_CONTAINER(g), 14);

	app->hostname_entry = gtk_entry_new();
	gtk_widget_set_hexpand(app->hostname_entry, TRUE);
	GtkWidget *save_host_btn = gtk_button_new_with_label("Save");
	g_signal_connect(save_host_btn, "clicked", G_CALLBACK(on_save_hostname), app);

	gtk_grid_attach(GTK_GRID(g), make_row_label("Hostname"), 0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(g), app->hostname_entry, 1, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(g), save_host_btn, 2, 0, 1, 1);

	app->net_mode_combo = gtk_combo_box_text_new();
	gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->net_mode_combo), "dhcp", "Automatic (DHCP)");
	gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->net_mode_combo), "static", "Manual (Static IPv4)");
	g_signal_connect(app->net_mode_combo, "changed", G_CALLBACK(on_net_mode_changed), app);

	app->ip_entry = gtk_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(app->ip_entry), "192.168.1.50");
	app->mask_entry = gtk_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(app->mask_entry), "255.255.255.0");
	app->gw_entry = gtk_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(app->gw_entry), "192.168.1.1");
	app->dns_entry = gtk_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(app->dns_entry), "1.1.1.1 8.8.8.8");

	gtk_grid_attach(GTK_GRID(g), make_row_label("IPv4 Method"), 0, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(g), app->net_mode_combo, 1, 1, 2, 1);
	gtk_grid_attach(GTK_GRID(g), make_row_label("IP Address"), 0, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(g), app->ip_entry, 1, 2, 2, 1);
	gtk_grid_attach(GTK_GRID(g), make_row_label("Subnet Mask"), 0, 3, 1, 1);
	gtk_grid_attach(GTK_GRID(g), app->mask_entry, 1, 3, 2, 1);
	gtk_grid_attach(GTK_GRID(g), make_row_label("Gateway"), 0, 4, 1, 1);
	gtk_grid_attach(GTK_GRID(g), app->gw_entry, 1, 4, 2, 1);
	gtk_grid_attach(GTK_GRID(g), make_row_label("DNS Servers"), 0, 5, 1, 1);
	gtk_grid_attach(GTK_GRID(g), app->dns_entry, 1, 5, 2, 1);

	GtkWidget *apply_net_btn = gtk_button_new_with_label("Apply Network Settings");
	gtk_style_context_add_class(gtk_widget_get_style_context(apply_net_btn), "suggested-action");
	gtk_widget_set_halign(apply_net_btn, GTK_ALIGN_END);
	g_signal_connect(apply_net_btn, "clicked", G_CALLBACK(on_apply_network), app);
	gtk_grid_attach(GTK_GRID(g), apply_net_btn, 1, 6, 2, 1);

	gtk_container_add(GTK_CONTAINER(card1), g);
	gtk_box_pack_start(GTK_BOX(box), card1, FALSE, FALSE, 0);

	load_network_config(app);
	return box;
}

/* ==================== Page 2b: Wi-Fi ==================== */

enum {
	WIFI_COL_SSID = 0,
	WIFI_COL_SECURITY,
	WIFI_COL_BAND,
	WIFI_COL_SIGNAL,
	WIFI_COL_STATUS,
	WIFI_COL_DBM,
	WIFI_COL_SAVED,
	WIFI_COL_CONNECTED,
	WIFI_N_COLS
};

typedef struct {
	char ssid[128];
	char security[24];
	char band[16];
	int dbm;
	int freq;
	gboolean is_saved;
	gboolean is_connected;
} WifiScanEntry;

static gboolean wifi_has_program(const char *prog)
{
	char *p = g_find_program_in_path(prog);
	if (p) {
		g_free(p);
		return TRUE;
	}
	char sbin[128];
	snprintf(sbin, sizeof(sbin), "/usr/sbin/%s", prog);
	if (access(sbin, X_OK) == 0)
		return TRUE;
	snprintf(sbin, sizeof(sbin), "/sbin/%s", prog);
	return access(sbin, X_OK) == 0;
}

static gboolean wifi_iface_is_up(const char *iface)
{
	char path[160], buf[64];
	unsigned int flags = 0;

	if (!iface || !iface[0])
		return FALSE;
	snprintf(path, sizeof(path), "/sys/class/net/%s/flags", iface);
	if (read_text_file(path, buf, sizeof(buf)) && sscanf(buf, "0x%x", &flags) == 1)
		return (flags & 0x1U) != 0; /* IFF_UP */
	return FALSE;
}

static void wifi_set_iface_up(const char *iface, gboolean up)
{
	if (!iface || !iface[0])
		return;
	const char *argv[] = { "ifconfig", iface, up ? "up" : "down", NULL };
	if (!run_cmd_capture(argv, NULL, NULL)) {
		const char *argv2[] = { "ip", "link", "set", iface, up ? "up" : "down", NULL };
		run_cmd_capture(argv2, NULL, NULL);
	}
}

static void wifi_kill_pidfile(const char *pidfile)
{
	char buf[64];
	if (read_text_file(pidfile, buf, sizeof(buf))) {
		long pid = strtol(buf, NULL, 10);
		if (pid > 1)
			kill((pid_t)pid, SIGTERM);
	}
	unlink(pidfile);
}

static void wifi_stop_daemons(const char *iface)
{
	char pidfile[128];

	if (!iface || !iface[0])
		return;
	snprintf(pidfile, sizeof(pidfile), "/var/run/udhcpc.%s.pid", iface);
	wifi_kill_pidfile(pidfile);
	snprintf(pidfile, sizeof(pidfile), "/var/run/wpa_supplicant-%s.pid", iface);
	wifi_kill_pidfile(pidfile);

	/* Also cleanly ask wpa_cli to terminate if started externally without our pidfile */
	const char *argv[] = { "/usr/sbin/wpa_cli", "-i", iface, "terminate", NULL };
	run_cmd_capture(argv, NULL, NULL);
}

static void wifi_get_link_info(const char *iface, char *ssid_out, size_t ssidsz,
			       int *dbm_out, int *freq_out, char *wpa_state_out, size_t stsz)
{
	char *out = NULL;

	ssid_out[0] = '\0';
	*dbm_out = 0;
	*freq_out = 0;
	if (wpa_state_out && stsz > 0)
		wpa_state_out[0] = '\0';

	if (!iface || !iface[0])
		return;

	if (wifi_has_program("iw")) {
		const char *argv[] = { "/usr/sbin/iw", "dev", iface, "link", NULL };
		if (run_cmd_capture(argv, &out, NULL) && out) {
			char **lines = g_strsplit(out, "\n", -1);
			for (int i = 0; lines && lines[i]; i++) {
				char *ln = lines[i];
				trim_whitespace(ln);
				if (g_str_has_prefix(ln, "SSID: ")) {
					snprintf(ssid_out, ssidsz, "%s", ln + 6);
				} else if (g_str_has_prefix(ln, "freq: ")) {
					*freq_out = atoi(ln + 6);
				} else if (g_str_has_prefix(ln, "signal: ")) {
					*dbm_out = atoi(ln + 8);
				}
			}
			g_strfreev(lines);
		}
		g_free(out);
		out = NULL;
	}

	if (wifi_has_program("wpa_cli")) {
		const char *argv[] = { "/usr/sbin/wpa_cli", "-i", iface, "status", NULL };
		if (run_cmd_capture(argv, &out, NULL) && out) {
			char **lines = g_strsplit(out, "\n", -1);
			for (int i = 0; lines && lines[i]; i++) {
				char *ln = lines[i];
				trim_whitespace(ln);
				if (g_str_has_prefix(ln, "ssid=") && !ssid_out[0]) {
					snprintf(ssid_out, ssidsz, "%s", ln + 5);
				} else if (g_str_has_prefix(ln, "freq=") && *freq_out == 0) {
					*freq_out = atoi(ln + 5);
				} else if (g_str_has_prefix(ln, "wpa_state=") && wpa_state_out && stsz > 0) {
					snprintf(wpa_state_out, stsz, "%s", ln + 10);
				}
			}
			g_strfreev(lines);
		}
		g_free(out);
	}
}

static void wpa_escape_append(GString *dst, const char *s)
{
	g_string_append_c(dst, '"');
	for (const char *p = s; *p; p++) {
		if (*p == '\\' || *p == '"')
			g_string_append_c(dst, '\\');
		g_string_append_c(dst, *p);
	}
	g_string_append_c(dst, '"');
}

static gboolean parse_wpa_quoted_value(const char *val, char *out, size_t outsz)
{
	size_t i = 0;
	const char *p = val;

	while (*p && isspace((unsigned char)*p))
		p++;
	if (*p != '"')
		return FALSE;
	p++;
	while (*p && *p != '"' && i + 1 < outsz) {
		if (*p == '\\' && p[1]) {
			p++;
		}
		out[i++] = *p++;
	}
	out[i] = '\0';
	return *p == '"';
}

static GHashTable *wpa_load_saved_ssids(void)
{
	GHashTable *set = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	FILE *f = fopen(WPA_CONF_PATH, "r");
	char line[512];
	gboolean in_net = FALSE;

	if (!f)
		return set;

	while (fgets(line, sizeof(line), f)) {
		trim_whitespace(line);
		if (g_str_has_prefix(line, "network={")) {
			in_net = TRUE;
			continue;
		}
		if (in_net && strcmp(line, "}") == 0) {
			in_net = FALSE;
			continue;
		}
		if (in_net && g_str_has_prefix(line, "ssid=")) {
			char ssid[128];
			if (parse_wpa_quoted_value(line + 5, ssid, sizeof(ssid)) && ssid[0])
				g_hash_table_add(set, g_strdup(ssid));
		}
	}
	fclose(f);
	return set;
}

static gboolean is_hex64(const char *s)
{
	if (!s || strlen(s) != 64)
		return FALSE;
	for (int i = 0; i < 64; i++) {
		if (!isxdigit((unsigned char)s[i]))
			return FALSE;
	}
	return TRUE;
}

/*
 * Rewrite /etc/wpa_supplicant/wpa_supplicant.conf preserving unrelated settings
 * and other saved networks.
 *   - remove_only == TRUE: removes the block for target_ssid.
 *   - psk == NULL && !remove_only: promotes existing saved block for target_ssid
 *     to highest priority (10) without changing its stored psk.
 *   - otherwise: inserts or replaces the block for target_ssid with priority=10.
 */
static gboolean wpa_conf_update_network(const char *target_ssid, const char *psk,
					const char *security, gboolean hidden,
					gboolean remove_only)
{
	GString *header = g_string_new("");
	GPtrArray *blocks = g_ptr_array_new_with_free_func(g_free);
	gboolean has_ctrl = FALSE, has_update = FALSE;
	char *existing_target_block = NULL;

	FILE *f = fopen(WPA_CONF_PATH, "r");
	if (f) {
		char line[512];
		gboolean in_net = FALSE;
		GString *cur = NULL;
		char cur_ssid[128] = "";

		while (fgets(line, sizeof(line), f)) {
			char check[512];
			snprintf(check, sizeof(check), "%s", line);
			trim_whitespace(check);

			if (!in_net) {
				if (g_str_has_prefix(check, "network={")) {
					in_net = TRUE;
					cur = g_string_new("network={\n");
					cur_ssid[0] = '\0';
				} else {
					if (g_str_has_prefix(check, "ctrl_interface="))
						has_ctrl = TRUE;
					if (g_str_has_prefix(check, "update_config="))
						has_update = TRUE;
					if (check[0] != '\0')
						g_string_append_printf(header, "%s\n", check);
				}
			} else {
				if (strcmp(check, "}") == 0) {
					g_string_append(cur, "}\n");
					if (cur_ssid[0] && strcmp(cur_ssid, target_ssid) == 0) {
						g_free(existing_target_block);
						existing_target_block = g_string_free(cur, FALSE);
					} else {
						g_ptr_array_add(blocks, g_string_free(cur, FALSE));
					}
					cur = NULL;
					in_net = FALSE;
				} else {
					if (g_str_has_prefix(check, "ssid="))
						parse_wpa_quoted_value(check + 5, cur_ssid, sizeof(cur_ssid));
					if (g_str_has_prefix(check, "priority="))
						continue; /* normalize priorities below */
					if (check[0] != '\0')
						g_string_append_printf(cur, "    %s\n", check);
				}
			}
		}
		if (cur)
			g_string_free(cur, TRUE);
		fclose(f);
	}

	GString *out = g_string_new("");
	if (!has_ctrl)
		g_string_append(out, "ctrl_interface=/var/run/wpa_supplicant\n");
	if (!has_update)
		g_string_append(out, "update_config=1\n");
	if (header->len > 0)
		g_string_append(out, header->str);
	g_string_append_c(out, '\n');

	/* Re-emit other saved networks with lower priority=1 */
	for (guint i = 0; i < blocks->len; i++) {
		const char *blk = blocks->pdata[i];
		const char *end = strrchr(blk, '}');
		if (end) {
			g_string_append_len(out, blk, (gssize)(end - blk));
			g_string_append(out, "    priority=1\n}\n\n");
		}
	}

	if (!remove_only) {
		if (!psk && existing_target_block) {
			const char *end = strrchr(existing_target_block, '}');
			if (end) {
				g_string_append_len(out, existing_target_block,
						    (gssize)(end - existing_target_block));
				g_string_append(out, "    priority=10\n}\n");
			}
		} else {
			g_string_append(out, "network={\n    ssid=");
			wpa_escape_append(out, target_ssid);
			g_string_append_c(out, '\n');
			if (hidden)
				g_string_append(out, "    scan_ssid=1\n");

			if (!security || strcmp(security, "Open") == 0) {
				g_string_append(out, "    key_mgmt=NONE\n");
			} else if (strcmp(security, "WEP") == 0) {
				g_string_append(out, "    key_mgmt=NONE\n    wep_tx_keyidx=0\n    wep_key0=");
				wpa_escape_append(out, psk ? psk : "");
				g_string_append_c(out, '\n');
			} else {
				if (strcmp(security, "WPA3") == 0) {
					g_string_append(out, "    key_mgmt=SAE\n    ieee80211w=2\n");
				} else if (strcmp(security, "WPA2/WPA3") == 0) {
					g_string_append(out, "    key_mgmt=WPA-PSK SAE\n    ieee80211w=1\n");
				} else {
					g_string_append(out, "    key_mgmt=WPA-PSK\n");
				}
				if (psk && is_hex64(psk)) {
					g_string_append_printf(out, "    psk=%s\n", psk);
				} else {
					g_string_append(out, "    psk=");
					wpa_escape_append(out, psk ? psk : "");
					g_string_append_c(out, '\n');
				}
			}
			g_string_append(out, "    priority=10\n}\n");
		}
	}

	gboolean ok = write_text_file(WPA_CONF_PATH, out->str, 0600);
	g_free(existing_target_block);
	g_ptr_array_free(blocks, TRUE);
	g_string_free(header, TRUE);
	g_string_free(out, TRUE);
	return ok;
}

static void wifi_cancel_scan(AppState *app)
{
	if (app->wifi_scan_io_id) {
		g_source_remove(app->wifi_scan_io_id);
		app->wifi_scan_io_id = 0;
	}
	if (app->wifi_scan_chan) {
		g_io_channel_unref(app->wifi_scan_chan);
		app->wifi_scan_chan = NULL;
	}
	if (app->wifi_scan_watch_id) {
		g_source_remove(app->wifi_scan_watch_id);
		app->wifi_scan_watch_id = 0;
	}
	if (app->wifi_scan_pid) {
		kill(app->wifi_scan_pid, SIGTERM);
		g_spawn_close_pid(app->wifi_scan_pid);
		app->wifi_scan_pid = 0;
	}
	if (app->wifi_scan_buf) {
		g_string_free(app->wifi_scan_buf, TRUE);
		app->wifi_scan_buf = NULL;
	}
	app->wifi_scanning = FALSE;
}

static void wifi_update_selection_buttons(AppState *app)
{
	if (!app->wifi_tree)
		return;
	GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(app->wifi_tree));
	GtkTreeModel *model = NULL;
	GtkTreeIter iter;
	gboolean has_sel = gtk_tree_selection_get_selected(sel, &model, &iter);
	gboolean is_saved = FALSE;

	if (has_sel)
		gtk_tree_model_get(model, &iter, WIFI_COL_SAVED, &is_saved, -1);

	gtk_widget_set_sensitive(app->wifi_connect_btn, has_sel);
	gtk_widget_set_sensitive(app->wifi_forget_btn, has_sel && is_saved);
}

static void refresh_wifi_status(AppState *app)
{
	if (!app->wifi_status_label || !app->wifi_iface[0])
		return;

	gboolean has_wpa = wifi_has_program("wpa_supplicant");
	gtk_widget_set_visible(app->wifi_tools_banner, !has_wpa);
	gtk_widget_set_sensitive(app->wifi_controls_box, has_wpa);

	gboolean is_up = wifi_iface_is_up(app->wifi_iface);
	app->wifi_updating_ui = TRUE;
	gtk_switch_set_active(GTK_SWITCH(app->wifi_enable_switch), is_up);
	app->wifi_updating_ui = FALSE;

	char ip[64], mac[64], oper[32], ssid[128], wpa_st[64];
	int dbm = 0, freq = 0;
	get_iface_summary(app->wifi_iface, ip, sizeof(ip), mac, sizeof(mac), oper, sizeof(oper));
	wifi_get_link_info(app->wifi_iface, ssid, sizeof(ssid), &dbm, &freq, wpa_st, sizeof(wpa_st));

	snprintf(app->wifi_connected_ssid, sizeof(app->wifi_connected_ssid), "%s", ssid);

	char summary[512];
	if (ssid[0]) {
		char sig[64] = "";
		if (dbm < 0)
			snprintf(sig, sizeof(sig), "   |   Signal: %d dBm", dbm);
		char frq[48] = "";
		if (freq > 0)
			snprintf(frq, sizeof(frq), " (%d MHz)", freq);
		snprintf(summary, sizeof(summary),
			 "Interface: %s (%s)   |   IPv4: %s\nConnected: %s%s%s\nMAC: %s",
			 app->wifi_iface, oper, ip, ssid, sig, frq, mac);
	} else {
		snprintf(summary, sizeof(summary),
			 "Interface: %s (%s)   |   IPv4: %s\nStatus: %s   |   MAC: %s",
			 app->wifi_iface, is_up ? oper : "disabled", ip,
			 wpa_st[0] ? wpa_st : (is_up ? "Not connected" : "Radio off"),
			 mac);
	}
	gtk_label_set_text(GTK_LABEL(app->wifi_status_label), summary);
	gtk_widget_set_sensitive(app->wifi_disconnect_btn, has_wpa && ssid[0] != '\0');
}

static int wifi_entry_cmp(gconstpointer a, gconstpointer b)
{
	const WifiScanEntry *ea = *(const WifiScanEntry *const *)a;
	const WifiScanEntry *eb = *(const WifiScanEntry *const *)b;

	if (ea->is_connected != eb->is_connected)
		return eb->is_connected - ea->is_connected;
	if (ea->is_saved != eb->is_saved)
		return eb->is_saved - ea->is_saved;
	return eb->dbm - ea->dbm;
}

static void wifi_populate_store_from_iw(AppState *app, const char *text)
{
	GHashTable *saved = wpa_load_saved_ssids();
	GHashTable *by_ssid = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);

	char **lines = g_strsplit(text ? text : "", "\n", -1);
	WifiScanEntry cur;
	gboolean have_bss = FALSE;
	gboolean in_rsn = FALSE, has_rsn = FALSE, has_wpa = FALSE;
	gboolean has_psk = FALSE, has_sae = FALSE, has_privacy = FALSE;

	#define FLUSH_BSS() do { \
		if (have_bss && cur.ssid[0]) { \
			if (has_rsn && has_sae && has_psk) \
				snprintf(cur.security, sizeof(cur.security), "WPA2/WPA3"); \
			else if (has_rsn && has_sae) \
				snprintf(cur.security, sizeof(cur.security), "WPA3"); \
			else if (has_rsn && has_wpa) \
				snprintf(cur.security, sizeof(cur.security), "WPA/WPA2"); \
			else if (has_rsn) \
				snprintf(cur.security, sizeof(cur.security), "WPA2"); \
			else if (has_wpa) \
				snprintf(cur.security, sizeof(cur.security), "WPA"); \
			else if (has_privacy) \
				snprintf(cur.security, sizeof(cur.security), "WEP"); \
			else \
				snprintf(cur.security, sizeof(cur.security), "Open"); \
			if (cur.freq >= 4900) \
				snprintf(cur.band, sizeof(cur.band), "5 GHz"); \
			else if (cur.freq > 0) \
				snprintf(cur.band, sizeof(cur.band), "2.4 GHz"); \
			else \
				snprintf(cur.band, sizeof(cur.band), "-"); \
			cur.is_saved = g_hash_table_contains(saved, cur.ssid); \
			cur.is_connected = (app->wifi_connected_ssid[0] && \
					    strcmp(cur.ssid, app->wifi_connected_ssid) == 0); \
			WifiScanEntry *prev = g_hash_table_lookup(by_ssid, cur.ssid); \
			if (!prev || cur.dbm > prev->dbm) { \
				WifiScanEntry *copy = g_memdup2(&cur, sizeof(cur)); \
				g_hash_table_replace(by_ssid, g_strdup(cur.ssid), copy); \
			} \
		} \
	} while (0)

	memset(&cur, 0, sizeof(cur));
	for (int i = 0; lines && lines[i]; i++) {
		char *raw = lines[i];
		if (g_str_has_prefix(raw, "BSS ")) {
			FLUSH_BSS();
			memset(&cur, 0, sizeof(cur));
			cur.dbm = -100;
			have_bss = TRUE;
			in_rsn = has_rsn = has_wpa = has_psk = has_sae = has_privacy = FALSE;
			continue;
		}
		if (!have_bss)
			continue;

		char *ln = raw;
		int indent = 0;
		while (*ln == '\t' || *ln == ' ') {
			indent += (*ln == '\t') ? 4 : 1;
			ln++;
		}
		trim_whitespace(ln);
		if (indent <= 4 && !g_str_has_prefix(ln, "*"))
			in_rsn = FALSE;

		if (g_str_has_prefix(ln, "freq: ")) {
			cur.freq = atoi(ln + 6);
		} else if (g_str_has_prefix(ln, "signal: ")) {
			cur.dbm = (int)strtod(ln + 8, NULL);
		} else if (g_str_has_prefix(ln, "SSID: ")) {
			const char *s = ln + 6;
			if (s[0] && strstr(s, "\\x00") == NULL)
				snprintf(cur.ssid, sizeof(cur.ssid), "%s", s);
		} else if (g_str_has_prefix(ln, "capability: ")) {
			if (strstr(ln, "Privacy"))
				has_privacy = TRUE;
		} else if (g_str_has_prefix(ln, "RSN:")) {
			has_rsn = TRUE;
			in_rsn = TRUE;
		} else if (g_str_has_prefix(ln, "WPA:")) {
			has_wpa = TRUE;
			in_rsn = FALSE;
		} else if (in_rsn && strstr(ln, "Authentication suites:")) {
			if (strstr(ln, "SAE"))
				has_sae = TRUE;
			if (strstr(ln, "PSK"))
				has_psk = TRUE;
		}
	}
	FLUSH_BSS();
	#undef FLUSH_BSS
	g_strfreev(lines);

	/* Also include connected SSID if scan missed it (e.g. hidden AP) */
	if (app->wifi_connected_ssid[0] &&
	    !g_hash_table_contains(by_ssid, app->wifi_connected_ssid)) {
		WifiScanEntry *e = g_new0(WifiScanEntry, 1);
		snprintf(e->ssid, sizeof(e->ssid), "%s", app->wifi_connected_ssid);
		snprintf(e->security, sizeof(e->security), "Saved");
		snprintf(e->band, sizeof(e->band), "-");
		e->dbm = -50;
		e->is_saved = g_hash_table_contains(saved, e->ssid);
		e->is_connected = TRUE;
		g_hash_table_replace(by_ssid, g_strdup(e->ssid), e);
	}

	GPtrArray *arr = g_ptr_array_new();
	GHashTableIter it;
	gpointer k, v;
	g_hash_table_iter_init(&it, by_ssid);
	while (g_hash_table_iter_next(&it, &k, &v))
		g_ptr_array_add(arr, v);
	g_ptr_array_sort(arr, wifi_entry_cmp);

	gtk_list_store_clear(app->wifi_store);
	for (guint i = 0; i < arr->len; i++) {
		WifiScanEntry *e = arr->pdata[i];
		int pct = (e->dbm + 100) * 2;
		if (pct < 0)
			pct = 0;
		if (pct > 100)
			pct = 100;
		char sig_str[40];
		snprintf(sig_str, sizeof(sig_str), "%d%% (%d dBm)", pct, e->dbm);
		const char *st_str = e->is_connected ? "Connected" : (e->is_saved ? "Saved" : "");

		GtkTreeIter iter;
		gtk_list_store_append(app->wifi_store, &iter);
		gtk_list_store_set(app->wifi_store, &iter,
				   WIFI_COL_SSID, e->ssid,
				   WIFI_COL_SECURITY, e->security,
				   WIFI_COL_BAND, e->band,
				   WIFI_COL_SIGNAL, sig_str,
				   WIFI_COL_STATUS, st_str,
				   WIFI_COL_DBM, e->dbm,
				   WIFI_COL_SAVED, e->is_saved,
				   WIFI_COL_CONNECTED, e->is_connected,
				   -1);
	}

	char msg[128];
	snprintf(msg, sizeof(msg), "Found %u Wi-Fi network%s on %s.",
		 arr->len, arr->len == 1 ? "" : "s", app->wifi_iface);
	set_status(app, msg);

	g_ptr_array_free(arr, TRUE);
	g_hash_table_destroy(by_ssid);
	g_hash_table_destroy(saved);
	wifi_update_selection_buttons(app);
}

static void wifi_populate_store_from_wpacli(AppState *app, const char *text)
{
	GHashTable *saved = wpa_load_saved_ssids();
	GHashTable *by_ssid = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	char **lines = g_strsplit(text ? text : "", "\n", -1);

	for (int i = 0; lines && lines[i]; i++) {
		if (i == 0 && g_str_has_prefix(lines[i], "bssid"))
			continue;
		char **cols = g_strsplit(lines[i], "\t", 5);
		if (cols && cols[0] && cols[1] && cols[2] && cols[3] && cols[4]) {
			char ssid[128];
			snprintf(ssid, sizeof(ssid), "%s", cols[4]);
			trim_whitespace(ssid);
			if (ssid[0]) {
				WifiScanEntry cur;
				memset(&cur, 0, sizeof(cur));
				snprintf(cur.ssid, sizeof(cur.ssid), "%s", ssid);
				cur.freq = atoi(cols[1]);
				cur.dbm = atoi(cols[2]);
				const char *fl = cols[3];
				if (strstr(fl, "SAE") && strstr(fl, "PSK"))
					snprintf(cur.security, sizeof(cur.security), "WPA2/WPA3");
				else if (strstr(fl, "SAE"))
					snprintf(cur.security, sizeof(cur.security), "WPA3");
				else if (strstr(fl, "WPA2") && strstr(fl, "WPA-"))
					snprintf(cur.security, sizeof(cur.security), "WPA/WPA2");
				else if (strstr(fl, "WPA2"))
					snprintf(cur.security, sizeof(cur.security), "WPA2");
				else if (strstr(fl, "WPA"))
					snprintf(cur.security, sizeof(cur.security), "WPA");
				else if (strstr(fl, "WEP"))
					snprintf(cur.security, sizeof(cur.security), "WEP");
				else
					snprintf(cur.security, sizeof(cur.security), "Open");
				snprintf(cur.band, sizeof(cur.band), "%s",
					 cur.freq >= 4900 ? "5 GHz" : (cur.freq > 0 ? "2.4 GHz" : "-"));
				cur.is_saved = g_hash_table_contains(saved, cur.ssid);
				cur.is_connected = (app->wifi_connected_ssid[0] &&
						    strcmp(cur.ssid, app->wifi_connected_ssid) == 0);
				WifiScanEntry *prev = g_hash_table_lookup(by_ssid, cur.ssid);
				if (!prev || cur.dbm > prev->dbm) {
					WifiScanEntry *copy = g_memdup2(&cur, sizeof(cur));
					g_hash_table_replace(by_ssid, g_strdup(cur.ssid), copy);
				}
			}
		}
		g_strfreev(cols);
	}
	g_strfreev(lines);

	GPtrArray *arr = g_ptr_array_new();
	GHashTableIter it;
	gpointer k, v;
	g_hash_table_iter_init(&it, by_ssid);
	while (g_hash_table_iter_next(&it, &k, &v))
		g_ptr_array_add(arr, v);
	g_ptr_array_sort(arr, wifi_entry_cmp);

	gtk_list_store_clear(app->wifi_store);
	for (guint i = 0; i < arr->len; i++) {
		WifiScanEntry *e = arr->pdata[i];
		int pct = (e->dbm + 100) * 2;
		if (pct < 0)
			pct = 0;
		if (pct > 100)
			pct = 100;
		char sig_str[40];
		snprintf(sig_str, sizeof(sig_str), "%d%% (%d dBm)", pct, e->dbm);
		const char *st_str = e->is_connected ? "Connected" : (e->is_saved ? "Saved" : "");

		GtkTreeIter iter;
		gtk_list_store_append(app->wifi_store, &iter);
		gtk_list_store_set(app->wifi_store, &iter,
				   WIFI_COL_SSID, e->ssid,
				   WIFI_COL_SECURITY, e->security,
				   WIFI_COL_BAND, e->band,
				   WIFI_COL_SIGNAL, sig_str,
				   WIFI_COL_STATUS, st_str,
				   WIFI_COL_DBM, e->dbm,
				   WIFI_COL_SAVED, e->is_saved,
				   WIFI_COL_CONNECTED, e->is_connected,
				   -1);
	}
	char msg[128];
	snprintf(msg, sizeof(msg), "Found %u Wi-Fi network%s on %s.",
		 arr->len, arr->len == 1 ? "" : "s", app->wifi_iface);
	set_status(app, msg);

	g_ptr_array_free(arr, TRUE);
	g_hash_table_destroy(by_ssid);
	g_hash_table_destroy(saved);
	wifi_update_selection_buttons(app);
}

static gboolean wifi_scan_io_cb(GIOChannel *src, GIOCondition cond, gpointer data)
{
	AppState *app = data;
	if (cond & (G_IO_IN | G_IO_PRI)) {
		char chunk[1024];
		gsize nread = 0;
		while (g_io_channel_read_chars(src, chunk, sizeof(chunk) - 1, &nread, NULL) ==
		       G_IO_STATUS_NORMAL && nread > 0) {
			if (app->wifi_scan_buf)
				g_string_append_len(app->wifi_scan_buf, chunk, (gssize)nread);
		}
	}
	if (cond & (G_IO_HUP | G_IO_ERR | G_IO_NVAL)) {
		app->wifi_scan_io_id = 0;
		g_io_channel_unref(src);
		app->wifi_scan_chan = NULL;
		return G_SOURCE_REMOVE;
	}
	return G_SOURCE_CONTINUE;
}

static void wifi_scan_done_cb(GPid pid, gint status, gpointer data)
{
	AppState *app = data;
	(void)status;

	app->wifi_scan_watch_id = 0;
	app->wifi_scan_pid = 0;
	g_spawn_close_pid(pid);

	/* Drain any remaining bytes on the pipe */
	if (app->wifi_scan_chan) {
		char chunk[1024];
		gsize nread = 0;
		while (g_io_channel_read_chars(app->wifi_scan_chan, chunk, sizeof(chunk) - 1,
					       &nread, NULL) == G_IO_STATUS_NORMAL && nread > 0) {
			if (app->wifi_scan_buf)
				g_string_append_len(app->wifi_scan_buf, chunk, (gssize)nread);
		}
		if (app->wifi_scan_io_id) {
			g_source_remove(app->wifi_scan_io_id);
			app->wifi_scan_io_id = 0;
		}
		g_io_channel_unref(app->wifi_scan_chan);
		app->wifi_scan_chan = NULL;
	}

	app->wifi_scanning = FALSE;
	gtk_button_set_label(GTK_BUTTON(app->wifi_scan_btn), "Scan Networks");
	gtk_widget_set_sensitive(app->wifi_scan_btn, TRUE);

	refresh_wifi_status(app);
	if (app->wifi_scan_buf && app->wifi_scan_buf->len > 0) {
		if (strstr(app->wifi_scan_buf->str, "BSS "))
			wifi_populate_store_from_iw(app, app->wifi_scan_buf->str);
		else
			wifi_populate_store_from_wpacli(app, app->wifi_scan_buf->str);
	} else {
		gtk_list_store_clear(app->wifi_store);
		set_status(app, "No Wi-Fi networks found (is the interface up?).");
	}

	if (app->wifi_scan_buf) {
		g_string_free(app->wifi_scan_buf, TRUE);
		app->wifi_scan_buf = NULL;
	}
}

static void wifi_start_scan(AppState *app)
{
	if (!app->wifi_iface[0] || app->wifi_scanning)
		return;

	wifi_set_iface_up(app->wifi_iface, TRUE);
	refresh_wifi_status(app);

	char cmd[256];
	if (wifi_has_program("iw")) {
		snprintf(cmd, sizeof(cmd),
			 "/usr/sbin/iw dev %s scan 2>/dev/null || iw dev %s scan 2>/dev/null",
			 app->wifi_iface, app->wifi_iface);
	} else if (wifi_has_program("wpa_cli")) {
		snprintf(cmd, sizeof(cmd),
			 "/usr/sbin/wpa_cli -i %s scan >/dev/null 2>&1; sleep 2; "
			 "/usr/sbin/wpa_cli -i %s scan_results 2>/dev/null",
			 app->wifi_iface, app->wifi_iface);
	} else {
		show_error_dialog(app->window, "Wi-Fi scan tools missing",
				  "Install iw and wpa-supplicant first.");
		return;
	}

	int out_fd = -1;
	const char *argv[] = { "/bin/sh", "-c", cmd, NULL };
	if (!g_spawn_async_with_pipes(NULL, (char **)argv, NULL,
				      G_SPAWN_DO_NOT_REAP_CHILD,
				      NULL, NULL, &app->wifi_scan_pid,
				      NULL, &out_fd, NULL, NULL)) {
		set_status(app, "Failed to start Wi-Fi scan.");
		return;
	}

	app->wifi_scanning = TRUE;
	app->wifi_scan_buf = g_string_new("");
	gtk_button_set_label(GTK_BUTTON(app->wifi_scan_btn), "Scanning...");
	gtk_widget_set_sensitive(app->wifi_scan_btn, FALSE);
	set_status(app, "Scanning for nearby Wi-Fi networks...");

	app->wifi_scan_chan = g_io_channel_unix_new(out_fd);
	g_io_channel_set_encoding(app->wifi_scan_chan, NULL, NULL);
	g_io_channel_set_flags(app->wifi_scan_chan, G_IO_FLAG_NONBLOCK, NULL);
	g_io_channel_set_close_on_unref(app->wifi_scan_chan, TRUE);
	app->wifi_scan_io_id = g_io_add_watch(app->wifi_scan_chan,
					      G_IO_IN | G_IO_HUP | G_IO_ERR,
					      wifi_scan_io_cb, app);
	app->wifi_scan_watch_id = g_child_watch_add(app->wifi_scan_pid,
						    wifi_scan_done_cb, app);
}

static gboolean wifi_run_mgr(const char *action, const char *iface)
{
	if (access("/usr/sbin/bcm7429-wifi-mgr", X_OK) != 0)
		return FALSE;
	const char *argv[] = { "/usr/sbin/bcm7429-wifi-mgr", action, iface, NULL };
	return run_cmd_capture(argv, NULL, NULL);
}

static gboolean wifi_read_mgr_state(const char *iface, char *out, size_t outsz)
{
	char path[128];
	if (!iface || !iface[0])
		return FALSE;
	snprintf(path, sizeof(path), "/var/run/bcm7429-wifi-%s.state", iface);
	if (!read_text_file(path, out, outsz))
		return FALSE;
	trim_whitespace(out);
	return out[0] != '\0';
}

static gboolean wifi_conn_poll_cb(gpointer data)
{
	AppState *app = data;
	char ssid[128], wpa_st[64], mgr_st[192], ip[64], mac[64], oper[32];
	int dbm = 0, freq = 0;

	if (!app->wifi_iface[0] || !is_wifi_interface(app->wifi_iface)) {
		app->wifi_conn_poll_id = 0;
		set_status(app, "Wi-Fi adapter was removed.");
		return G_SOURCE_REMOVE;
	}

	app->wifi_conn_ticks++;

	/* Abort immediately if bcm7429-wifi-mgr watchdog detected auth failure */
	if (wifi_read_mgr_state(app->wifi_iface, mgr_st, sizeof(mgr_st)) &&
	    g_str_has_prefix(mgr_st, "AUTH_FAILED")) {
		app->wifi_conn_poll_id = 0;
		refresh_wifi_status(app);
		const char *reason = strchr(mgr_st, '|');
		reason = (reason && reason[1]) ? (reason + 1)
					       : "Authentication failed (check Wi-Fi password).";
		set_status(app, reason);
		show_error_dialog(app->window, "Wi-Fi Authentication Failed", reason);
		return G_SOURCE_REMOVE;
	}

	wifi_get_link_info(app->wifi_iface, ssid, sizeof(ssid), &dbm, &freq,
			   wpa_st, sizeof(wpa_st));

	if (strcmp(wpa_st, "COMPLETED") == 0 || ssid[0]) {
		if (!app->wifi_dhcp_started) {
			app->wifi_dhcp_started = TRUE;
			/* If bcm7429-wifi-mgr/wpa_cli -a isn't present, kick udhcpc directly */
			if (access("/usr/sbin/bcm7429-wifi-action", X_OK) != 0) {
				char dpid[128];
				snprintf(dpid, sizeof(dpid), "/var/run/udhcpc.%s.pid", app->wifi_iface);
				wifi_kill_pidfile(dpid);
				const char *dargv[] = { "udhcpc", "-i", app->wifi_iface,
							"-p", dpid, "-b", "-R", NULL };
				g_spawn_async(NULL, (char **)dargv, NULL,
					      G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
					      G_SPAWN_STDERR_TO_DEV_NULL,
					      NULL, NULL, NULL, NULL);
			}
			set_status(app, "Associated! Requesting IPv4 address via DHCP...");
			return G_SOURCE_CONTINUE;
		}
		get_iface_summary(app->wifi_iface, ip, sizeof(ip), mac, sizeof(mac), oper, sizeof(oper));
		if (strcmp(ip, "Not assigned") != 0 || app->wifi_conn_ticks >= 25) {
			app->wifi_conn_poll_id = 0;
			refresh_wifi_status(app);
			refresh_network_status(app);
			char msg[256];
			if (strcmp(ip, "Not assigned") != 0)
				snprintf(msg, sizeof(msg), "Connected to %s (%s).",
					 ssid[0] ? ssid : app->wifi_target_ssid, ip);
			else
				snprintf(msg, sizeof(msg), "Associated with %s (waiting for DHCP).",
					 ssid[0] ? ssid : app->wifi_target_ssid);
			set_status(app, msg);
			return G_SOURCE_REMOVE;
		}
		return G_SOURCE_CONTINUE;
	}

	if (app->wifi_conn_ticks >= 22) {
		app->wifi_conn_poll_id = 0;
		wifi_run_mgr("disconnect", app->wifi_iface);
		refresh_wifi_status(app);
		set_status(app, "Wi-Fi connection timed out — aborted.");
		return G_SOURCE_REMOVE;
	}

	char msg[256];
	snprintf(msg, sizeof(msg), "Connecting to %s... (%s)",
		 app->wifi_target_ssid, wpa_st[0] ? wpa_st : "associating");
	set_status(app, msg);
	return G_SOURCE_CONTINUE;
}

static void wifi_apply_connection(AppState *app, const char *ssid, const char *psk,
				  const char *security, gboolean hidden)
{
	if (!app->wifi_iface[0])
		return;

	if (!wpa_conf_update_network(ssid, psk, security, hidden, FALSE)) {
		show_error_dialog(app->window, "Write failed",
				  "Could not update /etc/wpa_supplicant/wpa_supplicant.conf.");
		return;
	}

	conf_set_value("WIFI_IFACE", app->wifi_iface);
	if (gtk_switch_get_active(GTK_SWITCH(app->wifi_auto_switch)))
		conf_set_value("WIFI_AUTO", "1");

	if (app->wifi_conn_poll_id) {
		g_source_remove(app->wifi_conn_poll_id);
		app->wifi_conn_poll_id = 0;
	}

	if (!wifi_run_mgr("connect", app->wifi_iface)) {
		/* Direct fallback if helper script is missing */
		wifi_stop_daemons(app->wifi_iface);
		wifi_set_iface_up(app->wifi_iface, TRUE);
		g_mkdir_with_parents("/var/run/wpa_supplicant", 0755);

		char pidfile[128];
		snprintf(pidfile, sizeof(pidfile), "/var/run/wpa_supplicant-%s.pid", app->wifi_iface);
		const char *argv[] = {
			"/usr/sbin/wpa_supplicant", "-B", "-D", "nl80211",
			"-i", app->wifi_iface, "-c", WPA_CONF_PATH, "-P", pidfile, NULL
		};
		int rc = -1;
		if (!run_cmd_capture(argv, NULL, &rc)) {
			const char *argv2[] = {
				"wpa_supplicant", "-B",
				"-i", app->wifi_iface, "-c", WPA_CONF_PATH, "-P", pidfile, NULL
			};
			if (!run_cmd_capture(argv2, NULL, &rc)) {
				show_error_dialog(app->window, "wpa_supplicant failed",
						  "Could not start wpa_supplicant on this Wi-Fi interface.");
				return;
			}
		}
	}

	snprintf(app->wifi_target_ssid, sizeof(app->wifi_target_ssid), "%s", ssid);
	app->wifi_conn_ticks = 0;
	app->wifi_dhcp_started = FALSE;
	set_status(app, "Starting Wi-Fi association...");
	app->wifi_conn_poll_id = g_timeout_add_seconds(1, wifi_conn_poll_cb, app);
}

static void on_show_psk_toggled(GtkToggleButton *tb, gpointer data)
{
	gtk_entry_set_visibility(GTK_ENTRY(data), gtk_toggle_button_get_active(tb));
}

static void wifi_show_connect_dialog(AppState *app, const char *initial_ssid,
				     const char *initial_sec, gboolean is_saved,
				     gboolean is_hidden)
{
	GtkWidget *dlg = gtk_dialog_new_with_buttons(
		is_hidden ? "Connect to Hidden Wi-Fi" : "Connect to Wi-Fi Network",
		GTK_WINDOW(app->window),
		GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
		"Cancel", GTK_RESPONSE_CANCEL,
		"Connect", GTK_RESPONSE_ACCEPT,
		NULL);

	GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
	GtkWidget *g = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(g), 10);
	gtk_grid_set_column_spacing(GTK_GRID(g), 12);
	gtk_container_set_border_width(GTK_CONTAINER(g), 14);

	GtkWidget *ssid_entry = gtk_entry_new();
	gtk_widget_set_hexpand(ssid_entry, TRUE);
	if (initial_ssid && initial_ssid[0])
		gtk_entry_set_text(GTK_ENTRY(ssid_entry), initial_ssid);
	gtk_editable_set_editable(GTK_EDITABLE(ssid_entry), is_hidden);

	GtkWidget *sec_combo = gtk_combo_box_text_new();
	gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(sec_combo), "WPA2", "WPA / WPA2 Personal");
	gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(sec_combo), "WPA2/WPA3", "WPA2 / WPA3 Transition");
	gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(sec_combo), "WPA3", "WPA3 Personal (SAE)");
	gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(sec_combo), "Open", "Open (No Password)");
	gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(sec_combo), "WEP", "WEP (Legacy)");
	if (initial_sec && strcmp(initial_sec, "Open") == 0)
		gtk_combo_box_set_active_id(GTK_COMBO_BOX(sec_combo), "Open");
	else if (initial_sec && strcmp(initial_sec, "WPA3") == 0)
		gtk_combo_box_set_active_id(GTK_COMBO_BOX(sec_combo), "WPA3");
	else if (initial_sec && strcmp(initial_sec, "WPA2/WPA3") == 0)
		gtk_combo_box_set_active_id(GTK_COMBO_BOX(sec_combo), "WPA2/WPA3");
	else if (initial_sec && strcmp(initial_sec, "WEP") == 0)
		gtk_combo_box_set_active_id(GTK_COMBO_BOX(sec_combo), "WEP");
	else
		gtk_combo_box_set_active_id(GTK_COMBO_BOX(sec_combo), "WPA2");
	gtk_widget_set_sensitive(sec_combo, is_hidden);

	GtkWidget *psk_entry = gtk_entry_new();
	gtk_entry_set_visibility(GTK_ENTRY(psk_entry), FALSE);
	gtk_entry_set_activates_default(GTK_ENTRY(psk_entry), TRUE);
	if (is_saved)
		gtk_entry_set_placeholder_text(GTK_ENTRY(psk_entry), "Leave blank to use saved password");
	else
		gtk_entry_set_placeholder_text(GTK_ENTRY(psk_entry), "Enter Wi-Fi password");

	GtkWidget *show_cb = gtk_check_button_new_with_label("Show password");
	g_signal_connect(show_cb, "toggled", G_CALLBACK(on_show_psk_toggled), psk_entry);

	gboolean is_open = (initial_sec && strcmp(initial_sec, "Open") == 0 && !is_hidden);
	gtk_widget_set_sensitive(psk_entry, !is_open);
	gtk_widget_set_sensitive(show_cb, !is_open);

	gtk_grid_attach(GTK_GRID(g), make_row_label("Network Name (SSID)"), 0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(g), ssid_entry, 1, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(g), make_row_label("Security"), 0, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(g), sec_combo, 1, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(g), make_row_label("Password"), 0, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(g), psk_entry, 1, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(g), show_cb, 1, 3, 1, 1);

	gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
	gtk_container_add(GTK_CONTAINER(content), g);
	gtk_widget_show_all(dlg);

	if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
		const char *ssid = gtk_entry_get_text(GTK_ENTRY(ssid_entry));
		const char *sec = gtk_combo_box_get_active_id(GTK_COMBO_BOX(sec_combo));
		const char *psk = gtk_entry_get_text(GTK_ENTRY(psk_entry));

		if (!ssid || !ssid[0] || strlen(ssid) > 64) {
			show_error_dialog(app->window, "Invalid SSID",
					  "Please enter a valid Wi-Fi network name.");
		} else if (sec && strcmp(sec, "Open") != 0 && (!psk || !psk[0]) && !is_saved) {
			show_error_dialog(app->window, "Password required",
					  "Please enter the Wi-Fi password.");
		} else if (sec && strcmp(sec, "Open") != 0 && strcmp(sec, "WEP") != 0 &&
			   psk && psk[0] && strlen(psk) < 8) {
			show_error_dialog(app->window, "Password too short",
					  "WPA/WPA2/WPA3 passphrases must be at least 8 characters.");
		} else {
			const char *use_psk = (psk && psk[0]) ? psk : NULL;
			wifi_apply_connection(app, ssid, use_psk, sec ? sec : "WPA2", is_hidden);
		}
	}
	gtk_widget_destroy(dlg);
}

static void on_wifi_connect_clicked(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	(void)btn;
	GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(app->wifi_tree));
	GtkTreeModel *model = NULL;
	GtkTreeIter iter;

	if (!gtk_tree_selection_get_selected(sel, &model, &iter))
		return;

	char *ssid = NULL, *sec = NULL;
	gboolean is_saved = FALSE;
	gtk_tree_model_get(model, &iter,
			   WIFI_COL_SSID, &ssid,
			   WIFI_COL_SECURITY, &sec,
			   WIFI_COL_SAVED, &is_saved,
			   -1);

	if (ssid && ssid[0]) {
		if (sec && strcmp(sec, "Open") == 0)
			wifi_apply_connection(app, ssid, NULL, "Open", FALSE);
		else
			wifi_show_connect_dialog(app, ssid, sec, is_saved, FALSE);
	}
	g_free(ssid);
	g_free(sec);
}

static void on_wifi_row_activated(GtkTreeView *tv, GtkTreePath *path,
				  GtkTreeViewColumn *col, gpointer data)
{
	(void)tv;
	(void)path;
	(void)col;
	on_wifi_connect_clicked(NULL, data);
}

static void on_wifi_hidden_clicked(GtkButton *btn, gpointer data)
{
	(void)btn;
	wifi_show_connect_dialog(data, "", "WPA2", FALSE, TRUE);
}

static void on_wifi_disconnect_clicked(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	(void)btn;
	if (!app->wifi_iface[0])
		return;
	if (app->wifi_conn_poll_id) {
		g_source_remove(app->wifi_conn_poll_id);
		app->wifi_conn_poll_id = 0;
	}
	if (!wifi_run_mgr("disconnect", app->wifi_iface)) {
		wifi_stop_daemons(app->wifi_iface);
		const char *argv[] = { "ifconfig", app->wifi_iface, "0.0.0.0", NULL };
		run_cmd_capture(argv, NULL, NULL);
	}
	refresh_wifi_status(app);
	refresh_network_status(app);
	set_status(app, "Disconnected from Wi-Fi.");
}

static void on_wifi_forget_clicked(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	(void)btn;
	GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(app->wifi_tree));
	GtkTreeModel *model = NULL;
	GtkTreeIter iter;

	if (!gtk_tree_selection_get_selected(sel, &model, &iter))
		return;

	char *ssid = NULL;
	gtk_tree_model_get(model, &iter, WIFI_COL_SSID, &ssid, -1);
	if (!ssid || !ssid[0]) {
		g_free(ssid);
		return;
	}

	char msg[192];
	snprintf(msg, sizeof(msg), "Remove saved credentials for \"%s\"?", ssid);
	if (show_confirm_dialog(app->window, "Forget Wi-Fi Network?", msg)) {
		if (app->wifi_connected_ssid[0] && strcmp(app->wifi_connected_ssid, ssid) == 0) {
			if (!wifi_run_mgr("disconnect", app->wifi_iface))
				wifi_stop_daemons(app->wifi_iface);
		}
		wpa_conf_update_network(ssid, NULL, NULL, FALSE, TRUE);
		refresh_wifi_status(app);
		wifi_start_scan(app);
		set_status(app, "Saved Wi-Fi network removed.");
	}
	g_free(ssid);
}

static gboolean on_wifi_enable_switch_set(GtkSwitch *sw, gboolean state, gpointer data)
{
	AppState *app = data;
	(void)sw;
	if (app->wifi_updating_ui || !app->wifi_iface[0])
		return FALSE;

	if (state) {
		wifi_set_iface_up(app->wifi_iface, TRUE);
		set_status(app, "Wi-Fi interface enabled.");
		refresh_wifi_status(app);
		wifi_start_scan(app);
	} else {
		if (app->wifi_conn_poll_id) {
			g_source_remove(app->wifi_conn_poll_id);
			app->wifi_conn_poll_id = 0;
		}
		wifi_cancel_scan(app);
		if (!wifi_run_mgr("down", app->wifi_iface)) {
			wifi_stop_daemons(app->wifi_iface);
			wifi_set_iface_up(app->wifi_iface, FALSE);
		}
		gtk_list_store_clear(app->wifi_store);
		refresh_wifi_status(app);
		refresh_network_status(app);
		set_status(app, "Wi-Fi interface disabled.");
	}
	return FALSE;
}

static gboolean on_wifi_auto_switch_set(GtkSwitch *sw, gboolean state, gpointer data)
{
	AppState *app = data;
	(void)sw;
	conf_set_value("WIFI_AUTO", state ? "1" : "0");
	if (app->wifi_iface[0])
		conf_set_value("WIFI_IFACE", app->wifi_iface);
	set_status(app, state ? "Wi-Fi will auto-connect on boot."
			      : "Wi-Fi auto-connect on boot disabled.");
	return FALSE;
}

static void on_wifi_iface_changed(GtkComboBox *cb, gpointer data)
{
	AppState *app = data;
	if (app->wifi_updating_ui)
		return;
	const char *id = gtk_combo_box_get_active_id(cb);
	if (id && id[0]) {
		snprintf(app->wifi_iface, sizeof(app->wifi_iface), "%s", id);
		refresh_wifi_status(app);
	}
}

static void on_wifi_scan_clicked(GtkButton *btn, gpointer data)
{
	(void)btn;
	wifi_start_scan(data);
}

static void on_wifi_refresh_clicked(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	(void)btn;
	wifi_refresh_interfaces_visibility(app);
	refresh_wifi_status(app);
	set_status(app, "Wi-Fi status refreshed.");
}

static void on_wifi_install_tools_clicked(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	(void)btn;
	run_shell_log_dialog(app, "Install Wi-Fi Tools (opkg)",
			     "opkg update && opkg install wpa-supplicant iw wireless-regdb 2>&1");
	refresh_wifi_status(app);
}

static void on_wifi_selection_changed(GtkTreeSelection *sel, gpointer data)
{
	(void)sel;
	wifi_update_selection_buttons(data);
}

static void wifi_refresh_interfaces_visibility(AppState *app)
{
	GPtrArray *ifaces = detect_wifi_interfaces();
	gboolean has_wifi = (ifaces->len > 0);
	GString *sig = g_string_new("");
	for (guint i = 0; i < ifaces->len; i++) {
		if (i > 0)
			g_string_append_c(sig, ',');
		g_string_append(sig, ifaces->pdata[i]);
	}
	snprintf(app->wifi_ifaces_sig, sizeof(app->wifi_ifaces_sig), "%s", sig->str);
	g_string_free(sig, TRUE);

	app->wifi_updating_ui = TRUE;
	gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(app->wifi_iface_combo));
	for (guint i = 0; i < ifaces->len; i++) {
		const char *ifn = ifaces->pdata[i];
		gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->wifi_iface_combo), ifn, ifn);
	}

	if (has_wifi) {
		char saved_if[32] = "";
		conf_get_value("WIFI_IFACE", saved_if, sizeof(saved_if));
		if (app->wifi_iface[0] &&
		    gtk_combo_box_set_active_id(GTK_COMBO_BOX(app->wifi_iface_combo), app->wifi_iface)) {
			/* keep current selection */
		} else if (saved_if[0] &&
			   gtk_combo_box_set_active_id(GTK_COMBO_BOX(app->wifi_iface_combo), saved_if)) {
			snprintf(app->wifi_iface, sizeof(app->wifi_iface), "%s", saved_if);
		} else {
			gtk_combo_box_set_active(GTK_COMBO_BOX(app->wifi_iface_combo), 0);
			snprintf(app->wifi_iface, sizeof(app->wifi_iface), "%s", (char *)ifaces->pdata[0]);
		}
	} else {
		wifi_cancel_scan(app);
		if (app->wifi_conn_poll_id) {
			g_source_remove(app->wifi_conn_poll_id);
			app->wifi_conn_poll_id = 0;
		}
		if (app->wifi_store)
			gtk_list_store_clear(app->wifi_store);
		app->wifi_iface[0] = '\0';
		app->wifi_connected_ssid[0] = '\0';
		if (app->main_stack &&
		    g_strcmp0(gtk_stack_get_visible_child_name(GTK_STACK(app->main_stack)), "wifi") == 0)
			gtk_stack_set_visible_child_name(GTK_STACK(app->main_stack), "network");
	}
	app->wifi_updating_ui = FALSE;

	if (app->wifi_page_sw)
		gtk_widget_set_visible(app->wifi_page_sw, has_wifi);
	if (has_wifi)
		refresh_wifi_status(app);

	g_ptr_array_free(ifaces, TRUE);
}

static gboolean wifi_hotplug_timer_cb(gpointer data)
{
	AppState *app = data;
	GPtrArray *ifaces = detect_wifi_interfaces();
	GString *sig = g_string_new("");
	for (guint i = 0; i < ifaces->len; i++) {
		if (i > 0)
			g_string_append_c(sig, ',');
		g_string_append(sig, ifaces->pdata[i]);
	}
	gboolean changed = (strcmp(sig->str, app->wifi_ifaces_sig) != 0);
	g_string_free(sig, TRUE);
	g_ptr_array_free(ifaces, TRUE);

	if (changed) {
		wifi_refresh_interfaces_visibility(app);
		refresh_network_status(app);
		set_status(app, app->wifi_iface[0]
				? "Wi-Fi adapter detected."
				: "Wi-Fi adapter removed.");
	}
	return G_SOURCE_CONTINUE;
}

static GtkWidget *build_wifi_page(AppState *app)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	gtk_container_set_border_width(GTK_CONTAINER(box), 16);

	/* Missing tools banner (auto-hidden when wpa_supplicant is present) */
	app->wifi_tools_banner = make_card_box();
	GtkWidget *b_hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	gtk_container_set_border_width(GTK_CONTAINER(b_hbox), 12);
	GtkWidget *b_lbl = gtk_label_new(
		"Wi-Fi tools (wpa-supplicant / iw) are not installed yet.");
	gtk_widget_set_halign(b_lbl, GTK_ALIGN_START);
	gtk_label_set_line_wrap(GTK_LABEL(b_lbl), TRUE);
	GtkWidget *inst_btn = gtk_button_new_with_label("Install Wi-Fi Tools (opkg)");
	gtk_style_context_add_class(gtk_widget_get_style_context(inst_btn), "suggested-action");
	g_signal_connect(inst_btn, "clicked", G_CALLBACK(on_wifi_install_tools_clicked), app);
	gtk_box_pack_start(GTK_BOX(b_hbox), b_lbl, TRUE, TRUE, 0);
	gtk_box_pack_end(GTK_BOX(b_hbox), inst_btn, FALSE, FALSE, 0);
	gtk_container_add(GTK_CONTAINER(app->wifi_tools_banner), b_hbox);
	gtk_box_pack_start(GTK_BOX(box), app->wifi_tools_banner, FALSE, FALSE, 0);

	/* Card 1: Wi-Fi Status & Controls */
	gtk_box_pack_start(GTK_BOX(box), make_section_title("Wi-Fi Status"), FALSE, FALSE, 0);
	GtkWidget *card0 = make_card_box();
	GtkWidget *v0 = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	gtk_container_set_border_width(GTK_CONTAINER(v0), 14);

	GtkWidget *g0 = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(g0), 8);
	gtk_grid_set_column_spacing(GTK_GRID(g0), 12);

	app->wifi_iface_combo = gtk_combo_box_text_new();
	gtk_widget_set_hexpand(app->wifi_iface_combo, TRUE);
	g_signal_connect(app->wifi_iface_combo, "changed", G_CALLBACK(on_wifi_iface_changed), app);

	app->wifi_enable_switch = gtk_switch_new();
	gtk_widget_set_halign(app->wifi_enable_switch, GTK_ALIGN_END);
	g_signal_connect(app->wifi_enable_switch, "state-set",
			 G_CALLBACK(on_wifi_enable_switch_set), app);

	app->wifi_auto_switch = gtk_switch_new();
	gtk_widget_set_halign(app->wifi_auto_switch, GTK_ALIGN_END);
	char auto_val[16] = "1";
	conf_get_value("WIFI_AUTO", auto_val, sizeof(auto_val));
	gtk_switch_set_active(GTK_SWITCH(app->wifi_auto_switch), strcmp(auto_val, "0") != 0);
	g_signal_connect(app->wifi_auto_switch, "state-set",
			 G_CALLBACK(on_wifi_auto_switch_set), app);

	gtk_grid_attach(GTK_GRID(g0), make_row_label("Wireless Interface"), 0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(g0), app->wifi_iface_combo, 1, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(g0), make_row_label("Wi-Fi Enabled"), 0, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(g0), app->wifi_enable_switch, 1, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(g0), make_row_label("Auto-Connect on Boot"), 0, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(g0), app->wifi_auto_switch, 1, 2, 1, 1);

	gtk_box_pack_start(GTK_BOX(v0), g0, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(v0), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);

	GtkWidget *st_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	app->wifi_status_label = gtk_label_new("Checking Wi-Fi interface...");
	gtk_widget_set_halign(app->wifi_status_label, GTK_ALIGN_START);
	gtk_label_set_selectable(GTK_LABEL(app->wifi_status_label), TRUE);

	GtkWidget *st_btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	GtkWidget *wref_btn = gtk_button_new_with_label("Refresh");
	g_signal_connect(wref_btn, "clicked", G_CALLBACK(on_wifi_refresh_clicked), app);
	app->wifi_disconnect_btn = gtk_button_new_with_label("Disconnect");
	gtk_widget_set_sensitive(app->wifi_disconnect_btn, FALSE);
	g_signal_connect(app->wifi_disconnect_btn, "clicked",
			 G_CALLBACK(on_wifi_disconnect_clicked), app);
	gtk_box_pack_start(GTK_BOX(st_btns), wref_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(st_btns), app->wifi_disconnect_btn, FALSE, FALSE, 0);

	gtk_box_pack_start(GTK_BOX(st_row), app->wifi_status_label, TRUE, TRUE, 0);
	gtk_box_pack_end(GTK_BOX(st_row), st_btns, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(v0), st_row, FALSE, FALSE, 0);

	gtk_container_add(GTK_CONTAINER(card0), v0);
	gtk_box_pack_start(GTK_BOX(box), card0, FALSE, FALSE, 0);

	/* Card 2: Available Wi-Fi Networks */
	app->wifi_controls_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_box_pack_start(GTK_BOX(app->wifi_controls_box),
			   make_section_title("Available Networks"), FALSE, FALSE, 0);

	GtkWidget *card1 = make_card_box();
	GtkWidget *v1 = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	gtk_container_set_border_width(GTK_CONTAINER(v1), 12);

	GtkWidget *tb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	app->wifi_scan_btn = gtk_button_new_with_label("Scan Networks");
	gtk_style_context_add_class(gtk_widget_get_style_context(app->wifi_scan_btn), "suggested-action");
	g_signal_connect(app->wifi_scan_btn, "clicked", G_CALLBACK(on_wifi_scan_clicked), app);

	app->wifi_connect_btn = gtk_button_new_with_label("Connect...");
	gtk_widget_set_sensitive(app->wifi_connect_btn, FALSE);
	g_signal_connect(app->wifi_connect_btn, "clicked", G_CALLBACK(on_wifi_connect_clicked), app);

	GtkWidget *hidden_btn = gtk_button_new_with_label("Hidden Network...");
	g_signal_connect(hidden_btn, "clicked", G_CALLBACK(on_wifi_hidden_clicked), app);

	app->wifi_forget_btn = gtk_button_new_with_label("Forget");
	gtk_widget_set_sensitive(app->wifi_forget_btn, FALSE);
	g_signal_connect(app->wifi_forget_btn, "clicked", G_CALLBACK(on_wifi_forget_clicked), app);

	gtk_box_pack_start(GTK_BOX(tb), app->wifi_scan_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(tb), app->wifi_connect_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(tb), hidden_btn, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(tb), app->wifi_forget_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(v1), tb, FALSE, FALSE, 0);

	app->wifi_store = gtk_list_store_new(WIFI_N_COLS,
					     G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
					     G_TYPE_STRING, G_TYPE_STRING, G_TYPE_INT,
					     G_TYPE_BOOLEAN, G_TYPE_BOOLEAN);
	app->wifi_tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(app->wifi_store));
	gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(app->wifi_tree), TRUE);
	g_signal_connect(app->wifi_tree, "row-activated",
			 G_CALLBACK(on_wifi_row_activated), app);
	GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(app->wifi_tree));
	g_signal_connect(sel, "changed", G_CALLBACK(on_wifi_selection_changed), app);

	const char *col_titles[] = { "Network (SSID)", "Security", "Band", "Signal", "Status" };
	for (int c = 0; c < 5; c++) {
		GtkCellRenderer *ren = gtk_cell_renderer_text_new();
		GtkTreeViewColumn *col = gtk_tree_view_column_new_with_attributes(
			col_titles[c], ren, "text", c, NULL);
		if (c == 0)
			gtk_tree_view_column_set_expand(col, TRUE);
		gtk_tree_view_column_set_resizable(col, TRUE);
		gtk_tree_view_append_column(GTK_TREE_VIEW(app->wifi_tree), col);
	}

	GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw),
				       GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(sw), 200);
	gtk_container_add(GTK_CONTAINER(sw), app->wifi_tree);
	gtk_box_pack_start(GTK_BOX(v1), sw, TRUE, TRUE, 0);

	gtk_container_add(GTK_CONTAINER(card1), v1);
	gtk_box_pack_start(GTK_BOX(app->wifi_controls_box), card1, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(box), app->wifi_controls_box, TRUE, TRUE, 0);

	return box;
}

/* ==================== Page 3: Date & Time ==================== */

static void apply_env_tz_from_file(void)
{
	char tz[128];
	if (read_text_file(TZ_FILE_PATH, tz, sizeof(tz))) {
		trim_whitespace(tz);
		if (tz[0]) {
			setenv("TZ", tz, 1);
			tzset();
		}
	}
}

static gboolean update_clock_cb(gpointer data)
{
	AppState *app = data;
	time_t now = time(NULL);
	struct tm lt;
	char tbuf[64], dbuf[128];

	localtime_r(&now, &lt);
	strftime(tbuf, sizeof(tbuf), "%H:%M:%S", &lt);
	strftime(dbuf, sizeof(dbuf), "%A, %Y-%m-%d (%Z)", &lt);

	char *markup = g_markup_printf_escaped("<span size='xx-large' weight='bold'>%s</span>", tbuf);
	gtk_label_set_markup(GTK_LABEL(app->clock_label), markup);
	g_free(markup);
	gtk_label_set_text(GTK_LABEL(app->date_label), dbuf);
	return G_SOURCE_CONTINUE;
}

static void refresh_ntp_status(AppState *app)
{
	const char *argv[] = { "chronyc", "tracking", NULL };
	char *out = NULL;

	if (run_cmd_capture(argv, &out, NULL) && out) {
		char ref[128] = "Unknown", stratum[32] = "?", offset[128] = "?", leap[64] = "?";
		char **lines = g_strsplit(out, "\n", -1);
		for (int i = 0; lines && lines[i]; i++) {
			char *c = strchr(lines[i], ':');
			if (!c)
				continue;
			c++;
			while (*c == ' ')
				c++;
			if (g_str_has_prefix(lines[i], "Reference ID"))
				snprintf(ref, sizeof(ref), "%s", c);
			else if (g_str_has_prefix(lines[i], "Stratum"))
				snprintf(stratum, sizeof(stratum), "%s", c);
			else if (g_str_has_prefix(lines[i], "System time"))
				snprintf(offset, sizeof(offset), "%s", c);
			else if (g_str_has_prefix(lines[i], "Leap status"))
				snprintf(leap, sizeof(leap), "%s", c);
		}
		g_strfreev(lines);

		char msg[512];
		snprintf(msg, sizeof(msg),
			 "Status: %s   |   Stratum: %s\nRef: %s\nOffset: %s",
			 leap, stratum, ref, offset);
		gtk_label_set_text(GTK_LABEL(app->ntp_status_label), msg);
	} else {
		gtk_label_set_text(GTK_LABEL(app->ntp_status_label),
				   "chronyd not running or unreachable.");
	}
	g_free(out);
}

static void on_tz_combo_changed(GtkComboBox *cb, gpointer data)
{
	AppState *app = data;
	const char *tz = gtk_combo_box_get_active_id(cb);
	if (tz && tz[0])
		gtk_entry_set_text(GTK_ENTRY(app->tz_custom_entry), tz);
}

static void on_apply_timezone(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	const char *tz = gtk_entry_get_text(GTK_ENTRY(app->tz_custom_entry));
	char content[160];

	if (!tz || !tz[0] || strlen(tz) > 96) {
		show_error_dialog(app->window, "Invalid Timezone",
				  "Please select a timezone or enter a valid POSIX TZ string (e.g. ICT-7, UTC0).");
		return;
	}
	for (const char *p = tz; *p; p++) {
		if (isspace((unsigned char)*p) || *p == '\'' || *p == '"' || *p == ';') {
			show_error_dialog(app->window, "Invalid Timezone",
					  "POSIX TZ string must not contain spaces or shell characters.");
			return;
		}
	}

	snprintf(content, sizeof(content), "%s\n", tz);
	if (!write_text_file(TZ_FILE_PATH, content, 0644)) {
		show_error_dialog(app->window, "Write failed", "Could not write /etc/TZ.");
		return;
	}
	write_text_file(TZ_PROFILE_PATH,
			"[ -f /etc/TZ ] && export TZ=\"$(cat /etc/TZ)\"\n", 0644);

	setenv("TZ", tz, 1);
	tzset();
	update_clock_cb(app);
	reload_lxpanel_with_tz(TRUE);

	char msg[256];
	snprintf(msg, sizeof(msg), "Timezone updated to %s (taskbar clock reloaded).", tz);
	set_status(app, msg);
}

static void on_ntp_sync_now(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	const char *argv[] = { "chronyc", "makestep", NULL };
	if (run_cmd_capture(argv, NULL, NULL)) {
		refresh_ntp_status(app);
		update_clock_cb(app);
		set_status(app, "System clock synchronized via NTP.");
	} else {
		show_error_dialog(app->window, "NTP sync failed",
				  "chronyc makestep failed. Check that chronyd is running and online.");
	}
}

static void on_set_manual_dt(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	const char *dt = gtk_entry_get_text(GTK_ENTRY(app->manual_dt_entry));

	if (!dt || strlen(dt) < 16) {
		show_error_dialog(app->window, "Invalid Date/Time",
				  "Use format YYYY-MM-DD HH:MM:SS (e.g. 2026-12-31 12:00:00).");
		return;
	}
	const char *argv[] = { "date", "-s", dt, NULL };
	if (run_cmd_capture(argv, NULL, NULL)) {
		update_clock_cb(app);
		set_status(app, "System date & time updated.");
	} else {
		show_error_dialog(app->window, "Failed to set date/time",
				  "Check format: YYYY-MM-DD HH:MM:SS.");
	}
}

static GtkWidget *build_datetime_page(AppState *app)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	gtk_container_set_border_width(GTK_CONTAINER(box), 16);

	/* Live Clock Card */
	GtkWidget *clock_card = make_card_box();
	GtkWidget *cbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
	gtk_container_set_border_width(GTK_CONTAINER(cbox), 14);
	app->clock_label = gtk_label_new("");
	app->date_label = gtk_label_new("");
	gtk_box_pack_start(GTK_BOX(cbox), app->clock_label, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(cbox), app->date_label, FALSE, FALSE, 0);
	gtk_container_add(GTK_CONTAINER(clock_card), cbox);
	gtk_box_pack_start(GTK_BOX(box), clock_card, FALSE, FALSE, 0);

	/* Timezone Card */
	gtk_box_pack_start(GTK_BOX(box), make_section_title("Timezone"), FALSE, FALSE, 0);
	GtkWidget *tz_card = make_card_box();
	GtkWidget *gtz = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(gtz), 10);
	gtk_grid_set_column_spacing(GTK_GRID(gtz), 12);
	gtk_container_set_border_width(GTK_CONTAINER(gtz), 14);

	char cur_tz[128] = "UTC0";
	if (read_text_file(TZ_FILE_PATH, cur_tz, sizeof(cur_tz)))
		trim_whitespace(cur_tz);

	app->tz_combo = gtk_combo_box_text_new();
	gtk_widget_set_hexpand(app->tz_combo, TRUE);
	int matched = -1;
	for (int i = 0; i < (int)G_N_ELEMENTS(k_timezones); i++) {
		gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->tz_combo),
					  k_timezones[i].posix_tz, k_timezones[i].label);
		if (matched < 0 && strcmp(cur_tz, k_timezones[i].posix_tz) == 0)
			matched = i;
	}
	if (matched >= 0)
		gtk_combo_box_set_active(GTK_COMBO_BOX(app->tz_combo), matched);

	app->tz_custom_entry = gtk_entry_new();
	gtk_entry_set_text(GTK_ENTRY(app->tz_custom_entry), cur_tz);
	gtk_widget_set_hexpand(app->tz_custom_entry, TRUE);
	g_signal_connect(app->tz_combo, "changed", G_CALLBACK(on_tz_combo_changed), app);

	GtkWidget *apply_tz_btn = gtk_button_new_with_label("Apply");
	gtk_style_context_add_class(gtk_widget_get_style_context(apply_tz_btn), "suggested-action");
	g_signal_connect(apply_tz_btn, "clicked", G_CALLBACK(on_apply_timezone), app);

	gtk_grid_attach(GTK_GRID(gtz), make_row_label("Region Preset"), 0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(gtz), app->tz_combo, 1, 0, 2, 1);
	gtk_grid_attach(GTK_GRID(gtz), make_row_label("POSIX TZ Value"), 0, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(gtz), app->tz_custom_entry, 1, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(gtz), apply_tz_btn, 2, 1, 1, 1);

	gtk_container_add(GTK_CONTAINER(tz_card), gtz);
	gtk_box_pack_start(GTK_BOX(box), tz_card, FALSE, FALSE, 0);

	/* NTP & Manual Time Card */
	gtk_box_pack_start(GTK_BOX(box), make_section_title("NTP Synchronization & Manual Clock"), FALSE, FALSE, 0);
	GtkWidget *ntp_card = make_card_box();
	GtkWidget *gn = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(gn), 10);
	gtk_grid_set_column_spacing(GTK_GRID(gn), 12);
	gtk_container_set_border_width(GTK_CONTAINER(gn), 14);

	app->ntp_status_label = gtk_label_new("Checking chrony...");
	gtk_widget_set_halign(app->ntp_status_label, GTK_ALIGN_START);
	gtk_widget_set_hexpand(app->ntp_status_label, TRUE);
	GtkWidget *sync_btn = gtk_button_new_with_label("Sync NTP Now");
	g_signal_connect(sync_btn, "clicked", G_CALLBACK(on_ntp_sync_now), app);

	gtk_grid_attach(GTK_GRID(gn), app->ntp_status_label, 0, 0, 2, 1);
	gtk_grid_attach(GTK_GRID(gn), sync_btn, 2, 0, 1, 1);

	app->manual_dt_entry = gtk_entry_new();
	gtk_widget_set_hexpand(app->manual_dt_entry, TRUE);
	time_t now = time(NULL);
	struct tm lt;
	char dt_init[32];
	localtime_r(&now, &lt);
	strftime(dt_init, sizeof(dt_init), "%Y-%m-%d %H:%M:%S", &lt);
	gtk_entry_set_text(GTK_ENTRY(app->manual_dt_entry), dt_init);

	GtkWidget *set_dt_btn = gtk_button_new_with_label("Set Clock");
	g_signal_connect(set_dt_btn, "clicked", G_CALLBACK(on_set_manual_dt), app);

	gtk_grid_attach(GTK_GRID(gn), make_row_label("Manual Date/Time"), 0, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(gn), app->manual_dt_entry, 1, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(gn), set_dt_btn, 2, 1, 1, 1);

	gtk_container_add(GTK_CONTAINER(ntp_card), gn);
	gtk_box_pack_start(GTK_BOX(box), ntp_card, FALSE, FALSE, 0);

	update_clock_cb(app);
	refresh_ntp_status(app);
	app->clock_timer_id = g_timeout_add_seconds(1, update_clock_cb, app);
	return box;
}

/* ==================== Page 4: Audio & Input ==================== */

static void on_audio_test_done(GPid pid, gint status, gpointer data)
{
	AppState *app = data;
	app->audio_watch_id = 0;
	g_spawn_close_pid(pid);
	gtk_widget_set_sensitive(app->audio_test_btn, TRUE);
	if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
		gtk_label_set_text(GTK_LABEL(app->audio_status_label), "Stereo audio test completed.");
		set_status(app, "Audio test finished.");
	} else {
		gtk_label_set_text(GTK_LABEL(app->audio_status_label),
				   "Audio test failed (device busy or speaker-test missing).");
	}
}

static void on_audio_test_clicked(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	GPid pid = 0;
	const char *argv[] = { "speaker-test", "-c", "2", "-t", "wav", "-l", "1", NULL };

	gtk_widget_set_sensitive(app->audio_test_btn, FALSE);
	gtk_label_set_text(GTK_LABEL(app->audio_status_label), "Playing Front Left / Front Right...");

	if (g_spawn_async(NULL, (char **)argv, NULL,
			  G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD |
			  G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
			  NULL, NULL, &pid, NULL)) {
		app->audio_watch_id = g_child_watch_add(pid, on_audio_test_done, app);
	} else {
		gtk_widget_set_sensitive(app->audio_test_btn, TRUE);
		gtk_label_set_text(GTK_LABEL(app->audio_status_label),
				   "Could not launch speaker-test.");
	}
}

static void on_open_mixer_clicked(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	const char *argv[] = { "alsamixergui", NULL };
	if (!g_spawn_async(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH,
			   NULL, NULL, NULL, NULL)) {
		show_error_dialog(app->window, "Audio Mixer unavailable",
				  "Could not launch alsamixergui.");
	}
}

static void on_apply_kb_layout(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	const char *code = gtk_combo_box_get_active_id(GTK_COMBO_BOX(app->kb_combo));
	if (!code || !code[0])
		return;

	gboolean live_ok = apply_xkb_layout_live(code);
	write_xkb_xorg_conf(code);
	conf_set_value("KB_LAYOUT", code);

	if (live_ok) {
		char msg[128];
		snprintf(msg, sizeof(msg), "Keyboard layout switched to '%s' and saved.", code);
		set_status(app, msg);
	} else {
		show_error_dialog(app->window, "Live keyboard switch failed",
				  "Saved to Xorg config, but xkbcomp could not apply the layout immediately.");
	}
}

static GtkWidget *build_audio_input_page(AppState *app)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	gtk_container_set_border_width(GTK_CONTAINER(box), 16);

	/* Audio Card */
	gtk_box_pack_start(GTK_BOX(box), make_section_title("Audio Output"), FALSE, FALSE, 0);
	GtkWidget *card1 = make_card_box();
	GtkWidget *v1 = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	gtk_container_set_border_width(GTK_CONTAINER(v1), 14);

	char cards_txt[1024] = "No ALSA sound cards detected.";
	if (read_text_file("/proc/asound/cards", cards_txt, sizeof(cards_txt)))
		trim_whitespace(cards_txt);

	app->audio_info_label = gtk_label_new(cards_txt);
	gtk_widget_set_halign(app->audio_info_label, GTK_ALIGN_START);
	gtk_label_set_selectable(GTK_LABEL(app->audio_info_label), TRUE);

	GtkWidget *btn_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	app->audio_test_btn = gtk_button_new_with_label("Test Stereo Sound (HDMI + RCA)");
	gtk_style_context_add_class(gtk_widget_get_style_context(app->audio_test_btn), "suggested-action");
	g_signal_connect(app->audio_test_btn, "clicked", G_CALLBACK(on_audio_test_clicked), app);

	GtkWidget *mixer_btn = gtk_button_new_with_label("Open ALSA Mixer");
	g_signal_connect(mixer_btn, "clicked", G_CALLBACK(on_open_mixer_clicked), app);

	gtk_box_pack_start(GTK_BOX(btn_row), app->audio_test_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(btn_row), mixer_btn, FALSE, FALSE, 0);

	app->audio_status_label = gtk_label_new("Simultaneous PCM output to HDMI & Analog RCA L/R.");
	gtk_widget_set_halign(app->audio_status_label, GTK_ALIGN_START);

	gtk_box_pack_start(GTK_BOX(v1), app->audio_info_label, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(v1), btn_row, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(v1), app->audio_status_label, FALSE, FALSE, 0);
	gtk_container_add(GTK_CONTAINER(card1), v1);
	gtk_box_pack_start(GTK_BOX(box), card1, FALSE, FALSE, 0);

	/* Keyboard Layout Card */
	gtk_box_pack_start(GTK_BOX(box), make_section_title("Keyboard Input"), FALSE, FALSE, 0);
	GtkWidget *card2 = make_card_box();
	GtkWidget *g2 = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(g2), 10);
	gtk_grid_set_column_spacing(GTK_GRID(g2), 12);
	gtk_container_set_border_width(GTK_CONTAINER(g2), 14);

	app->kb_combo = gtk_combo_box_text_new();
	gtk_widget_set_hexpand(app->kb_combo, TRUE);
	for (int i = 0; i < (int)G_N_ELEMENTS(k_kb_layouts); i++) {
		gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->kb_combo),
					  k_kb_layouts[i].code, k_kb_layouts[i].label);
	}
	char saved_kb[32] = "us";
	conf_get_value("KB_LAYOUT", saved_kb, sizeof(saved_kb));
	if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(app->kb_combo), saved_kb))
		gtk_combo_box_set_active(GTK_COMBO_BOX(app->kb_combo), 0);

	GtkWidget *apply_kb_btn = gtk_button_new_with_label("Apply");
	gtk_style_context_add_class(gtk_widget_get_style_context(apply_kb_btn), "suggested-action");
	g_signal_connect(apply_kb_btn, "clicked", G_CALLBACK(on_apply_kb_layout), app);

	gtk_grid_attach(GTK_GRID(g2), make_row_label("Keyboard Layout"), 0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(g2), app->kb_combo, 1, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(g2), apply_kb_btn, 2, 0, 1, 1);

	gtk_container_add(GTK_CONTAINER(card2), g2);
	gtk_box_pack_start(GTK_BOX(box), card2, FALSE, FALSE, 0);

	return box;
}

/* ==================== Page 5: System & Power ==================== */

static void refresh_system_info(AppState *app)
{
	struct utsname u;
	char buf[256];

	if (uname(&u) == 0) {
		snprintf(buf, sizeof(buf), "%s %s (%s)", u.sysname, u.release, u.machine);
		gtk_label_set_text(GTK_LABEL(app->sys_kernel_val), buf);
	}

	/* CPU */
	char cpu_txt[2048];
	char cpu_model[128] = "Broadcom BMIPS5000";
	int cores = 0;
	if (read_text_file("/proc/cpuinfo", cpu_txt, sizeof(cpu_txt))) {
		char **lines = g_strsplit(cpu_txt, "\n", -1);
		for (int i = 0; lines && lines[i]; i++) {
			if (g_str_has_prefix(lines[i], "processor"))
				cores++;
			else if (g_str_has_prefix(lines[i], "cpu model")) {
				char *c = strchr(lines[i], ':');
				if (c) {
					c++;
					while (*c == ' ')
						c++;
					snprintf(cpu_model, sizeof(cpu_model), "%s", c);
				}
			}
		}
		g_strfreev(lines);
	}
	snprintf(buf, sizeof(buf), "%s (%d threads)", cpu_model, cores > 0 ? cores : 1);
	gtk_label_set_text(GTK_LABEL(app->sys_cpu_val), buf);

	/* Memory */
	char mem_txt[2048];
	long total_kb = 0, avail_kb = 0, free_kb = 0;
	if (read_text_file("/proc/meminfo", mem_txt, sizeof(mem_txt))) {
		char **lines = g_strsplit(mem_txt, "\n", -1);
		for (int i = 0; lines && lines[i]; i++) {
			sscanf(lines[i], "MemTotal: %ld kB", &total_kb);
			sscanf(lines[i], "MemAvailable: %ld kB", &avail_kb);
			sscanf(lines[i], "MemFree: %ld kB", &free_kb);
		}
		g_strfreev(lines);
	}
	if (!avail_kb)
		avail_kb = free_kb;
	long used_mb = (total_kb - avail_kb) / 1024;
	long total_mb = total_kb / 1024;
	snprintf(buf, sizeof(buf), "%ld MB used / %ld MB total (%ld MB available)",
		 used_mb, total_mb, avail_kb / 1024);
	gtk_label_set_text(GTK_LABEL(app->sys_mem_val), buf);

	/* Disk */
	struct statvfs st;
	if (statvfs("/", &st) == 0) {
		double total_gb = ((double)st.f_blocks * st.f_frsize) / (1024.0 * 1024.0 * 1024.0);
		double free_gb = ((double)st.f_bavail * st.f_frsize) / (1024.0 * 1024.0 * 1024.0);
		snprintf(buf, sizeof(buf), "%.2f GB used / %.2f GB total (%.2f GB free)",
			 total_gb - free_gb, total_gb, free_gb);
		gtk_label_set_text(GTK_LABEL(app->sys_disk_val), buf);
	}

	/* Uptime */
	char up_txt[128];
	double up_sec = 0;
	if (read_text_file("/proc/uptime", up_txt, sizeof(up_txt)) &&
	    sscanf(up_txt, "%lf", &up_sec) == 1) {
		long s = (long)up_sec;
		long d = s / 86400;
		long h = (s % 86400) / 3600;
		long m = (s % 3600) / 60;
		if (d > 0)
			snprintf(buf, sizeof(buf), "%ldd %ldh %ldm", d, h, m);
		else
			snprintf(buf, sizeof(buf), "%ldh %ldm %lds", h, m, s % 60);
		gtk_label_set_text(GTK_LABEL(app->sys_uptime_val), buf);
	}

	/* IP */
	char ip[64], mac[64], state[32];
	get_eth0_summary(ip, sizeof(ip), mac, sizeof(mac), state, sizeof(state));
	GString *net_s = g_string_new("");
	g_string_append_printf(net_s, "eth0: %s (%s)", ip, mac);
	GPtrArray *wifis = detect_wifi_interfaces();
	for (guint i = 0; i < wifis->len; i++) {
		const char *wif = wifis->pdata[i];
		char wip[64], wmac[64], wstate[32];
		get_iface_summary(wif, wip, sizeof(wip), wmac, sizeof(wmac), wstate, sizeof(wstate));
		g_string_append_printf(net_s, "\n%s: %s (%s)", wif, wip, wmac);
	}
	g_ptr_array_free(wifis, TRUE);
	gtk_label_set_text(GTK_LABEL(app->sys_ip_val), net_s->str);
	g_string_free(net_s, TRUE);
}

static gboolean set_root_password(const char *pw)
{
	int pfd[2];
	pid_t pid;
	int status = 0;

	if (pipe(pfd) < 0)
		return FALSE;

	pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		return FALSE;
	}
	if (pid == 0) {
		int devnull = open("/dev/null", O_WRONLY);
		dup2(pfd[0], STDIN_FILENO);
		if (devnull >= 0) {
			dup2(devnull, STDOUT_FILENO);
			dup2(devnull, STDERR_FILENO);
			close(devnull);
		}
		close(pfd[0]);
		close(pfd[1]);
		execlp("passwd", "passwd", "root", (char *)NULL);
		_exit(127);
	}

	close(pfd[0]);
	char payload[300];
	snprintf(payload, sizeof(payload), "%s\n%s\n", pw, pw);
	ssize_t wr = write(pfd[1], payload, strlen(payload));
	(void)wr;
	memset(payload, 0, sizeof(payload));
	close(pfd[1]);

	if (waitpid(pid, &status, 0) < 0)
		return FALSE;
	return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static void on_change_password_clicked(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	GtkWidget *dlg = gtk_dialog_new_with_buttons(
		"Change Root Password", GTK_WINDOW(app->window),
		GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
		"Cancel", GTK_RESPONSE_CANCEL,
		"Change Password", GTK_RESPONSE_ACCEPT,
		NULL);

	GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
	GtkWidget *g = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(g), 8);
	gtk_grid_set_column_spacing(GTK_GRID(g), 10);
	gtk_container_set_border_width(GTK_CONTAINER(g), 14);

	GtkWidget *pw1 = gtk_entry_new();
	gtk_entry_set_visibility(GTK_ENTRY(pw1), FALSE);
	GtkWidget *pw2 = gtk_entry_new();
	gtk_entry_set_visibility(GTK_ENTRY(pw2), FALSE);

	gtk_grid_attach(GTK_GRID(g), make_row_label("New Password"), 0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(g), pw1, 1, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(g), make_row_label("Confirm Password"), 0, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(g), pw2, 1, 1, 1, 1);
	gtk_container_add(GTK_CONTAINER(content), g);
	gtk_widget_show_all(dlg);

	if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
		const char *s1 = gtk_entry_get_text(GTK_ENTRY(pw1));
		const char *s2 = gtk_entry_get_text(GTK_ENTRY(pw2));
		if (!s1[0] || strlen(s1) > 120) {
			show_error_dialog(app->window, "Invalid password",
					  "Password cannot be empty.");
		} else if (strcmp(s1, s2) != 0) {
			show_error_dialog(app->window, "Passwords do not match",
					  "Please enter the same password twice.");
		} else if (set_root_password(s1)) {
			set_status(app, "Root password updated.");
		} else {
			show_error_dialog(app->window, "Password change failed",
					  "passwd command returned an error.");
		}
	}
	gtk_widget_destroy(dlg);
}

typedef struct {
	GtkWidget *dialog;
	GtkTextBuffer *buf;
	GtkWidget *close_btn;
	GIOChannel *chan;
	guint io_watch_id;
	guint child_watch_id;
	GPid pid;
} OpkgRunCtx;

static gboolean opkg_io_cb(GIOChannel *src, GIOCondition cond, gpointer data)
{
	OpkgRunCtx *ctx = data;
	if (cond & (G_IO_IN | G_IO_PRI)) {
		char chunk[512];
		gsize nread = 0;
		GIOStatus st = g_io_channel_read_chars(src, chunk, sizeof(chunk) - 1, &nread, NULL);
		if (st == G_IO_STATUS_NORMAL && nread > 0) {
			GtkTextIter end;
			gtk_text_buffer_get_end_iter(ctx->buf, &end);
			gtk_text_buffer_insert(ctx->buf, &end, chunk, (gint)nread);
		}
	}
	if (cond & (G_IO_HUP | G_IO_ERR | G_IO_NVAL)) {
		ctx->io_watch_id = 0;
		g_io_channel_unref(src);
		ctx->chan = NULL;
		return G_SOURCE_REMOVE;
	}
	return G_SOURCE_CONTINUE;
}

static void opkg_done_cb(GPid pid, gint status, gpointer data)
{
	OpkgRunCtx *ctx = data;
	ctx->child_watch_id = 0;
	ctx->pid = 0;
	g_spawn_close_pid(pid);
	GtkTextIter end;
	gtk_text_buffer_get_end_iter(ctx->buf, &end);
	if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
		gtk_text_buffer_insert(ctx->buf, &end, "\n--- opkg update completed successfully ---\n", -1);
	else
		gtk_text_buffer_insert(ctx->buf, &end, "\n--- opkg update finished with errors ---\n", -1);
	gtk_widget_set_sensitive(ctx->close_btn, TRUE);
}

static void run_shell_log_dialog(AppState *app, const char *title, const char *shell_cmd)
{
	GtkWidget *dlg = gtk_dialog_new();
	gtk_window_set_title(GTK_WINDOW(dlg), title);
	gtk_window_set_transient_for(GTK_WINDOW(dlg), GTK_WINDOW(app->window));
	gtk_window_set_modal(GTK_WINDOW(dlg), TRUE);
	gtk_window_set_destroy_with_parent(GTK_WINDOW(dlg), TRUE);
	gtk_window_set_default_size(GTK_WINDOW(dlg), 560, 340);

	OpkgRunCtx *ctx = g_new0(OpkgRunCtx, 1);
	ctx->dialog = dlg;
	ctx->close_btn = gtk_dialog_add_button(GTK_DIALOG(dlg), "Close", GTK_RESPONSE_CLOSE);
	gtk_widget_set_sensitive(ctx->close_btn, FALSE);

	GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw),
				       GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
	GtkWidget *tv = gtk_text_view_new();
	gtk_text_view_set_editable(GTK_TEXT_VIEW(tv), FALSE);
	gtk_text_view_set_monospace(GTK_TEXT_VIEW(tv), TRUE);
	ctx->buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv));
	gtk_container_add(GTK_CONTAINER(sw), tv);
	gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))),
			   sw, TRUE, TRUE, 8);
	gtk_widget_show_all(dlg);

	int out_fd = -1;
	const char *argv[] = { "/bin/sh", "-c", shell_cmd, NULL };
	if (g_spawn_async_with_pipes(NULL, (char **)argv, NULL,
				     G_SPAWN_DO_NOT_REAP_CHILD,
				     NULL, NULL, &ctx->pid, NULL, &out_fd, NULL, NULL)) {
		ctx->chan = g_io_channel_unix_new(out_fd);
		g_io_channel_set_encoding(ctx->chan, NULL, NULL);
		g_io_channel_set_flags(ctx->chan, G_IO_FLAG_NONBLOCK, NULL);
		g_io_channel_set_close_on_unref(ctx->chan, TRUE);
		ctx->io_watch_id = g_io_add_watch(ctx->chan, G_IO_IN | G_IO_HUP | G_IO_ERR,
						  opkg_io_cb, ctx);
		ctx->child_watch_id = g_child_watch_add(ctx->pid, opkg_done_cb, ctx);
	} else {
		gtk_text_buffer_set_text(ctx->buf, "Failed to launch command.\n", -1);
		gtk_widget_set_sensitive(ctx->close_btn, TRUE);
	}

	gtk_dialog_run(GTK_DIALOG(dlg));
	if (ctx->io_watch_id)
		g_source_remove(ctx->io_watch_id);
	if (ctx->chan)
		g_io_channel_unref(ctx->chan);
	if (ctx->child_watch_id)
		g_source_remove(ctx->child_watch_id);
	if (ctx->pid)
		g_spawn_close_pid(ctx->pid);
	gtk_widget_destroy(dlg);
	g_free(ctx);
}

static void on_opkg_update_clicked(GtkButton *btn, gpointer data)
{
	(void)btn;
	run_shell_log_dialog(data, "Package Feed Update (opkg update)", "opkg update 2>&1");
}

static void on_restart_desktop_clicked(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	if (!show_confirm_dialog(app->window, "Restart X11 Desktop?",
				 "All open graphical applications will close and the desktop will restart."))
		return;
	const char *argv[] = {
		"/bin/sh", "-c",
		"setsid /etc/init.d/S90desktop restart >/dev/null 2>&1 &",
		NULL
	};
	g_spawn_async(NULL, (char **)argv, NULL,
		      G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
		      NULL, NULL, NULL, NULL);
}

static void on_reboot_clicked(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	if (!show_confirm_dialog(app->window, "Reboot System?",
				 "The BCM7429 box will reboot immediately."))
		return;
	const char *argv[] = { "reboot", NULL };
	g_spawn_async(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH,
		      NULL, NULL, NULL, NULL);
}

static void on_poweroff_clicked(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	if (!show_confirm_dialog(app->window, "Power Off System?",
				 "The BCM7429 box will shut down safely."))
		return;
	const char *argv[] = { "poweroff", NULL };
	g_spawn_async(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH,
		      NULL, NULL, NULL, NULL);
}

static void on_sys_refresh_clicked(GtkButton *btn, gpointer data)
{
	(void)btn;
	refresh_system_info(data);
	set_status(data, "System information refreshed.");
}

static GtkWidget *make_info_value_label(void)
{
	GtkWidget *lbl = gtk_label_new("-");
	gtk_widget_set_halign(lbl, GTK_ALIGN_START);
	gtk_widget_set_hexpand(lbl, TRUE);
	gtk_label_set_selectable(GTK_LABEL(lbl), TRUE);
	return lbl;
}

static GtkWidget *build_system_page(AppState *app)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	gtk_container_set_border_width(GTK_CONTAINER(box), 16);

	/* Hardware & OS Info */
	GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_box_pack_start(GTK_BOX(hdr), make_section_title("System Information"), TRUE, TRUE, 0);
	GtkWidget *ref_btn = gtk_button_new_with_label("Refresh");
	g_signal_connect(ref_btn, "clicked", G_CALLBACK(on_sys_refresh_clicked), app);
	gtk_box_pack_end(GTK_BOX(hdr), ref_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), hdr, FALSE, FALSE, 0);

	GtkWidget *card1 = make_card_box();
	GtkWidget *g = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(g), 8);
	gtk_grid_set_column_spacing(GTK_GRID(g), 14);
	gtk_container_set_border_width(GTK_CONTAINER(g), 14);

	app->sys_kernel_val = make_info_value_label();
	app->sys_cpu_val    = make_info_value_label();
	app->sys_mem_val    = make_info_value_label();
	app->sys_disk_val   = make_info_value_label();
	app->sys_uptime_val = make_info_value_label();
	app->sys_ip_val     = make_info_value_label();

	gtk_grid_attach(GTK_GRID(g), make_row_label("Kernel:"),     0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(g), app->sys_kernel_val,           1, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(g), make_row_label("Processor:"),  0, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(g), app->sys_cpu_val,              1, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(g), make_row_label("Memory:"),     0, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(g), app->sys_mem_val,              1, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(g), make_row_label("Storage (/):"),0, 3, 1, 1);
	gtk_grid_attach(GTK_GRID(g), app->sys_disk_val,             1, 3, 1, 1);
	gtk_grid_attach(GTK_GRID(g), make_row_label("Uptime:"),     0, 4, 1, 1);
	gtk_grid_attach(GTK_GRID(g), app->sys_uptime_val,           1, 4, 1, 1);
	gtk_grid_attach(GTK_GRID(g), make_row_label("Network:"),    0, 5, 1, 1);
	gtk_grid_attach(GTK_GRID(g), app->sys_ip_val,               1, 5, 1, 1);

	gtk_container_add(GTK_CONTAINER(card1), g);
	gtk_box_pack_start(GTK_BOX(box), card1, FALSE, FALSE, 0);

	/* Maintenance & Power */
	gtk_box_pack_start(GTK_BOX(box), make_section_title("Maintenance & Power"), FALSE, FALSE, 0);
	GtkWidget *card2 = make_card_box();
	GtkWidget *v2 = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	gtk_container_set_border_width(GTK_CONTAINER(v2), 14);

	GtkWidget *maint_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	GtkWidget *pw_btn = gtk_button_new_with_label("Change Root Password...");
	g_signal_connect(pw_btn, "clicked", G_CALLBACK(on_change_password_clicked), app);
	GtkWidget *opkg_btn = gtk_button_new_with_label("Update Package Lists (opkg)");
	g_signal_connect(opkg_btn, "clicked", G_CALLBACK(on_opkg_update_clicked), app);
	gtk_box_pack_start(GTK_BOX(maint_row), pw_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(maint_row), opkg_btn, FALSE, FALSE, 0);

	GtkWidget *pwr_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	GtkWidget *restart_btn = gtk_button_new_with_label("Restart Desktop");
	g_signal_connect(restart_btn, "clicked", G_CALLBACK(on_restart_desktop_clicked), app);
	GtkWidget *reboot_btn = gtk_button_new_with_label("Reboot");
	g_signal_connect(reboot_btn, "clicked", G_CALLBACK(on_reboot_clicked), app);
	GtkWidget *off_btn = gtk_button_new_with_label("Power Off");
	gtk_style_context_add_class(gtk_widget_get_style_context(off_btn), "destructive-action");
	g_signal_connect(off_btn, "clicked", G_CALLBACK(on_poweroff_clicked), app);

	gtk_box_pack_start(GTK_BOX(pwr_row), restart_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(pwr_row), reboot_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(pwr_row), off_btn, FALSE, FALSE, 0);

	gtk_box_pack_start(GTK_BOX(v2), maint_row, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(v2), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
	gtk_box_pack_start(GTK_BOX(v2), pwr_row, FALSE, FALSE, 0);

	gtk_container_add(GTK_CONTAINER(card2), v2);
	gtk_box_pack_start(GTK_BOX(box), card2, FALSE, FALSE, 0);

	refresh_system_info(app);
	return box;
}

/* ==================== CLI Headless Modes & Main ==================== */

static int run_apply_fb_cli(void)
{
	char res[32];
	int w = 0, h = 0;

	if (!conf_get_value("RESOLUTION", res, sizeof(res)))
		return 0;
	if (sscanf(res, "%dx%d", &w, &h) == 2)
		apply_fb0_resolution(w, h);
	return 0;
}

static int run_apply_session_cli(void)
{
	char val[64];

	if (conf_get_value("DPI", val, sizeof(val))) {
		int dpi = atoi(val);
		if (dpi >= 72 && dpi <= 240)
			write_xresources_dpi(dpi);
	}
	if (conf_get_value("KB_LAYOUT", val, sizeof(val)) && val[0])
		apply_xkb_layout_live(val);
	return 0;
}

static GtkWidget *wrap_scrolled(GtkWidget *child)
{
	GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw),
				       GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_container_add(GTK_CONTAINER(sw), child);
	return sw;
}

static void apply_css(void)
{
	static const char *css =
		".settings-card { border-radius: 6px; }\n"
		".status-bar { padding: 6px 12px; font-size: 92%; opacity: 0.85; }\n";
	GtkCssProvider *prov = gtk_css_provider_new();
	gtk_css_provider_load_from_data(prov, css, -1, NULL);
	gtk_style_context_add_provider_for_screen(
		gdk_screen_get_default(),
		GTK_STYLE_PROVIDER(prov),
		GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
	g_object_unref(prov);
}

int main(int argc, char **argv)
{
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--apply-fb") == 0)
			return run_apply_fb_cli();
		if (strcmp(argv[i], "--apply-session") == 0)
			return run_apply_session_cli();
		if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			printf("Usage: bcm7429-settings [--apply-fb | --apply-session]\n");
			return 0;
		}
	}

	apply_env_tz_from_file();
	gtk_init(&argc, &argv);
	apply_css();

	AppState app;
	memset(&app, 0, sizeof(app));

	app.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	gtk_window_set_title(GTK_WINDOW(app.window), "BCM7429 Settings");
	gtk_window_set_default_size(GTK_WINDOW(app.window), 760, 520);
	gtk_window_set_icon_name(GTK_WINDOW(app.window), "preferences-system");
	gtk_window_set_position(GTK_WINDOW(app.window), GTK_WIN_POS_CENTER);
	g_signal_connect(app.window, "destroy", G_CALLBACK(gtk_main_quit), NULL);

	GtkWidget *root_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	GtkWidget *main_hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);

	GtkWidget *stack = gtk_stack_new();
	app.main_stack = stack;
	gtk_stack_set_transition_type(GTK_STACK(stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
	gtk_stack_set_transition_duration(GTK_STACK(stack), 120);

	gtk_stack_add_titled(GTK_STACK(stack), wrap_scrolled(build_display_page(&app)),
			     "display", "Display");
	gtk_stack_add_titled(GTK_STACK(stack), wrap_scrolled(build_network_page(&app)),
			     "network", "Network");
	GtkWidget *wifi_inner = build_wifi_page(&app);
	app.wifi_page_sw = wrap_scrolled(wifi_inner);
	gtk_widget_show_all(wifi_inner);
	gtk_widget_set_no_show_all(app.wifi_page_sw, TRUE);
	gtk_stack_add_titled(GTK_STACK(stack), app.wifi_page_sw, "wifi", "Wi-Fi");
	gtk_stack_add_titled(GTK_STACK(stack), wrap_scrolled(build_datetime_page(&app)),
			     "datetime", "Date & Time");
	gtk_stack_add_titled(GTK_STACK(stack), wrap_scrolled(build_audio_input_page(&app)),
			     "audio", "Audio & Input");
	gtk_stack_add_titled(GTK_STACK(stack), wrap_scrolled(build_system_page(&app)),
			     "system", "System & Power");

	GtkWidget *sidebar = gtk_stack_sidebar_new();
	gtk_stack_sidebar_set_stack(GTK_STACK_SIDEBAR(sidebar), GTK_STACK(stack));
	gtk_widget_set_size_request(sidebar, 165, -1);

	gtk_box_pack_start(GTK_BOX(main_hbox), sidebar, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(main_hbox), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(main_hbox), stack, TRUE, TRUE, 0);

	app.status_label = gtk_label_new("Ready");
	gtk_widget_set_halign(app.status_label, GTK_ALIGN_START);
	gtk_style_context_add_class(gtk_widget_get_style_context(app.status_label), "status-bar");

	gtk_box_pack_start(GTK_BOX(root_vbox), main_hbox, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(root_vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(root_vbox), app.status_label, FALSE, FALSE, 0);

	gtk_container_add(GTK_CONTAINER(app.window), root_vbox);
	gtk_widget_show_all(app.window);
	wifi_refresh_interfaces_visibility(&app);
	app.wifi_hotplug_id = g_timeout_add_seconds(2, wifi_hotplug_timer_cb, &app);

	gtk_main();

	wifi_cancel_scan(&app);
	if (app.wifi_hotplug_id)
		g_source_remove(app.wifi_hotplug_id);
	if (app.wifi_conn_poll_id)
		g_source_remove(app.wifi_conn_poll_id);
	if (app.status_clear_id)
		g_source_remove(app.status_clear_id);
	if (app.clock_timer_id)
		g_source_remove(app.clock_timer_id);
	if (app.net_refresh_id)
		g_source_remove(app.net_refresh_id);
	if (app.audio_watch_id)
		g_source_remove(app.audio_watch_id);
	return 0;
}
