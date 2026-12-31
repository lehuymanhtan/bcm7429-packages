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
				g_string_append_printf(out, "%s=%s\n", key, val);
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
		g_string_append_printf(out, "%s=%s\n", key, val);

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

static void get_eth0_summary(char *ip_out, size_t ipsz, char *mac_out, size_t macsz,
			     char *state_out, size_t stsz)
{
	char *out = NULL;
	const char *argv[] = { "ifconfig", "eth0", NULL };

	snprintf(ip_out, ipsz, "Not assigned");
	snprintf(mac_out, macsz, "Unknown");
	snprintf(state_out, stsz, "unknown");

	if (read_text_file("/sys/class/net/eth0/address", mac_out, macsz))
		trim_whitespace(mac_out);
	if (read_text_file("/sys/class/net/eth0/operstate", state_out, stsz))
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
		}
	}
	g_free(out);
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

	char summary[512];
	snprintf(summary, sizeof(summary),
		 "Interface: eth0 (%s)   |   IPv4: %s\nMAC: %s   |   DNS: %s",
		 state, ip, mac, dns);
	gtk_label_set_text(GTK_LABEL(app->net_status_label), summary);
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
	(void)btn;
	refresh_network_status(data);
	set_status(data, "Network status refreshed.");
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
	snprintf(buf, sizeof(buf), "%s (%s)", ip, mac);
	gtk_label_set_text(GTK_LABEL(app->sys_ip_val), buf);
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

static void on_opkg_update_clicked(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	GtkWidget *dlg = gtk_dialog_new();
	gtk_window_set_title(GTK_WINDOW(dlg), "Package Feed Update (opkg update)");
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
	const char *argv[] = { "/bin/sh", "-c", "opkg update 2>&1", NULL };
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
		gtk_text_buffer_set_text(ctx->buf, "Failed to launch opkg update.\n", -1);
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

static void on_restart_desktop_clicked(GtkButton *btn, gpointer data)
{
	AppState *app = data;
	if (!show_confirm_dialog(app->window, "Restart X11 Desktop?",
				 "All open graphical applications will close and the desktop will restart."))
		return;
	const char *argv[] = { "/etc/init.d/S90desktop", "restart", NULL };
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
	gtk_stack_set_transition_type(GTK_STACK(stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
	gtk_stack_set_transition_duration(GTK_STACK(stack), 120);

	gtk_stack_add_titled(GTK_STACK(stack), wrap_scrolled(build_display_page(&app)),
			     "display", "Display");
	gtk_stack_add_titled(GTK_STACK(stack), wrap_scrolled(build_network_page(&app)),
			     "network", "Network");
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

	gtk_main();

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
