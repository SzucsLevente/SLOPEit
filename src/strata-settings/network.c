// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 01 NETWORK, through ConnMan's D-Bus API (net.connman). While Settings
 * runs it is ConnMan's agent: when a secured network needs its password (or
 * a hidden network its name), ConnMan asks here.
 */
#include <string.h>

#include "settings.h"

#define AGENT_PATH "/org/strata/settings/agent"

static GtkWidget *wifi_sw, *air_sw, *wifi_list, *wired_list, *details, *scan_button, *net_status;
static guint sub_id, refresh_timer, agent_reg;
static gboolean have_connman, agent_registered, loading;

static GVariant *cm_call(const char *path, const char *iface, const char *method, GVariant *args, const char *type)
{
	if (!S.system_bus)
		return NULL;
	return g_dbus_connection_call_sync(S.system_bus, "net.connman", path, iface, method, args,
					   type ? G_VARIANT_TYPE(type) : NULL, G_DBUS_CALL_FLAGS_NONE, 3000, NULL, NULL);
}

static void call_done(GObject *src, GAsyncResult *res, gpointer what)
{
	GError *e = NULL;
	GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &e);
	if (v) {
		g_variant_unref(v);
		return;
	}
	const char *msg = e->message;
	if (strstr(msg, "InvalidKey") || strstr(msg, "invalid-key"))
		msg = "wrong password";
	else if (strstr(msg, "Canceled") || strstr(msg, "OperationAborted"))
		msg = NULL;
	else if (strstr(msg, "AlreadyConnected"))
		msg = NULL;
	if (msg)
		toast("%s: %s", (const char *)what, msg);
	g_error_free(e);
}

static void cm_async(const char *path, const char *iface, const char *method, GVariant *args, int timeout, const char *what)
{
	if (S.system_bus)
		g_dbus_connection_call(S.system_bus, "net.connman", path, iface, method, args, NULL, G_DBUS_CALL_FLAGS_NONE,
				       timeout, NULL, call_done, (gpointer)what);
}

/* ------------------------------------------------------------------ agent */

static const char agent_xml[] =
	"<node><interface name='net.connman.Agent'>"
	"<method name='Release'/>"
	"<method name='ReportError'><arg type='o' direction='in'/><arg type='s' direction='in'/></method>"
	"<method name='RequestBrowser'><arg type='o' direction='in'/><arg type='s' direction='in'/></method>"
	"<method name='RequestInput'><arg type='o' direction='in'/><arg type='a{sv}' direction='in'/>"
	"<arg type='a{sv}' direction='out'/></method>"
	"<method name='Cancel'/>"
	"</interface></node>";

static char *service_name(const char *path)
{
	GVariant *v = cm_call("/", "net.connman.Manager", "GetServices", NULL, "(a(oa{sv}))");
	char *name = NULL;
	if (v) {
		GVariantIter *it;
		const char *p;
		GVariant *props;
		g_variant_get(v, "(a(oa{sv}))", &it);
		while (g_variant_iter_next(it, "(&o@a{sv})", &p, &props)) {
			const char *n;
			if (!name && !strcmp(p, path) && g_variant_lookup(props, "Name", "&s", &n))
				name = g_strdup(n);
			g_variant_unref(props);
		}
		g_variant_iter_free(it);
		g_variant_unref(v);
	}
	return name;
}

static void agent_method(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *method,
			 GVariant *params, GDBusMethodInvocation *inv, gpointer d)
{
	(void)c; (void)sender; (void)path; (void)iface; (void)d;
	if (!strcmp(method, "RequestInput")) {
		const char *svc;
		GVariant *fields;
		g_variant_get(params, "(&o@a{sv})", &svc, &fields);
		/* Ask for what ConnMan marks mandatory: Name (hidden networks),
		 * Identity (enterprise), Passphrase or Password. */
		static const char *const keys[] = { "Name", "Identity", "Passphrase", "Password" };
		static const char *const labels[] = { "Network name", "User name", "Password", "Password" };
		const char *ask[4], *lbl[4];
		gboolean secret[4];
		int n = 0;
		for (int i = 0; i < 4; i++) {
			GVariant *f = g_variant_lookup_value(fields, keys[i], G_VARIANT_TYPE("a{sv}"));
			if (!f)
				continue;
			const char *req = "optional";
			g_variant_lookup(f, "Requirement", "&s", &req);
			if (!strcmp(req, "mandatory")) {
				ask[n] = keys[i];
				lbl[n] = labels[i];
				secret[n] = i >= 2;
				n++;
			}
			g_variant_unref(f);
		}
		char *name = service_name(svc);
		char *text = g_strdup_printf("“%s” is secured. Its password is usually printed on the router.",
					     name && *name ? name : "This network");
		char *vals[4] = { 0 };
		gboolean ok = n > 0 && form_dialog(name && *name ? name : "Hidden network", text, "Connect", n, lbl, secret, NULL, vals);
		g_free(text);
		g_free(name);
		if (!ok) {
			g_dbus_method_invocation_return_dbus_error(inv, "net.connman.Agent.Error.Canceled", "Cancelled");
		} else {
			GVariantBuilder b;
			g_variant_builder_init(&b, G_VARIANT_TYPE("a{sv}"));
			for (int i = 0; i < n; i++) {
				g_variant_builder_add(&b, "{sv}", ask[i], g_variant_new_string(vals[i]));
				explicit_bzero(vals[i], strlen(vals[i]));
				g_free(vals[i]);
			}
			g_dbus_method_invocation_return_value(inv, g_variant_new("(a{sv})", &b));
		}
		g_variant_unref(fields);
	} else if (!strcmp(method, "ReportError")) {
		const char *svc, *err;
		g_variant_get(params, "(&o&s)", &svc, &err);
		toast("Could not connect: %s", !strcmp(err, "invalid-key") ? "wrong password" : err);
		g_dbus_method_invocation_return_value(inv, NULL);
	} else if (!strcmp(method, "RequestBrowser")) {
		/* A captive portal (hotel, café): open its login page. */
		const char *svc, *url;
		g_variant_get(params, "(&o&s)", &svc, &url);
		const char *argv[] = { "xdg-open", url, NULL };
		spawn_detached(argv);
		g_dbus_method_invocation_return_value(inv, NULL);
	} else {
		if (!strcmp(method, "Release"))
			agent_registered = FALSE;
		g_dbus_method_invocation_return_value(inv, NULL);
	}
}

static const GDBusInterfaceVTable agent_vtable = { agent_method, NULL, NULL, { 0 } };

void network_agent_register(void)
{
	if (!S.system_bus || agent_reg)
		return;
	GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(agent_xml, NULL);
	agent_reg = g_dbus_connection_register_object(S.system_bus, AGENT_PATH, info->interfaces[0], &agent_vtable, NULL,
						      NULL, NULL);
	g_dbus_node_info_unref(info);
	GVariant *v = cm_call("/", "net.connman.Manager", "RegisterAgent", g_variant_new("(o)", AGENT_PATH), NULL);
	agent_registered = v != NULL;
	if (v)
		g_variant_unref(v);
}

void network_agent_unregister(void)
{
	if (agent_registered) {
		GVariant *v = cm_call("/", "net.connman.Manager", "UnregisterAgent", g_variant_new("(o)", AGENT_PATH), NULL);
		if (v)
			g_variant_unref(v);
		agent_registered = FALSE;
	}
	if (agent_reg)
		g_dbus_connection_unregister_object(S.system_bus, agent_reg);
	agent_reg = 0;
}

/* ------------------------------------------------------------------- page */

static void service_connect(GtkButton *b, gpointer d)
{
	(void)d;
	const char *path = g_object_get_data(G_OBJECT(b), "strata-path");
	/* ConnMan may ask the agent for a password: the call waits for it. */
	cm_async(path, "net.connman.Service", "Connect", NULL, 120000, "Could not connect");
	gtk_button_set_label(b, "connecting…");
	gtk_widget_set_sensitive(GTK_WIDGET(b), FALSE);
}

static void service_disconnect(GtkButton *b, gpointer d)
{
	(void)d;
	cm_async(g_object_get_data(G_OBJECT(b), "strata-path"), "net.connman.Service", "Disconnect", NULL, 10000, "Disconnect");
}

static void service_forget(GtkButton *b, gpointer d)
{
	(void)d;
	const char *name = g_object_get_data(G_OBJECT(b), "strata-name");
	char *t = g_strdup_printf("Forget “%s”?", name ? name : "this network");
	if (confirm(t, "Its password is deleted; joining again asks for it.", "Forget"))
		cm_async(g_object_get_data(G_OBJECT(b), "strata-path"), "net.connman.Service", "Remove", NULL, 10000, "Forget");
	g_free(t);
}

static GtkWidget *button_for(const char *label, const char *path, const char *name, GCallback cb)
{
	GtkWidget *b = gtk_button_new_with_label(label);
	g_object_set_data_full(G_OBJECT(b), "strata-path", g_strdup(path), g_free);
	g_object_set_data_full(G_OBJECT(b), "strata-name", g_strdup(name), g_free);
	g_signal_connect(b, "clicked", cb, NULL);
	return b;
}

static const char *bars(int strength)
{
	return strength >= 75 ? "▂▄▆█" : strength >= 50 ? "▂▄▆ " :
	       strength >= 25 ? "▂▄  " : "▂   ";
}

static const char *state_text(const char *st)
{
	if (!strcmp(st, "online") || !strcmp(st, "ready")) return "connected";
	if (!strcmp(st, "association") || !strcmp(st, "configuration")) return "connecting…";
	if (!strcmp(st, "failure")) return "failed";
	if (!strcmp(st, "disconnect")) return "disconnecting…";
	return "";
}

static void add_details(const char *name, GVariant *props)
{
	box_clear(details);
	GtkWidget *s = section_new(details, "CONNECTION");
	row_value(s, "Network", name);
	GVariant *ip = g_variant_lookup_value(props, "IPv4", G_VARIANT_TYPE("a{sv}"));
	if (ip) {
		const char *a = "", *gw = "", *method = "";
		g_variant_lookup(ip, "Address", "&s", &a);
		g_variant_lookup(ip, "Gateway", "&s", &gw);
		g_variant_lookup(ip, "Method", "&s", &method);
		char *av = g_strdup_printf("%s%s%s", a, *method ? "  ·  " : "", method);
		row_value(s, "Address (IPv4)", av);
		g_free(av);
		row_value(s, "Router", gw);
		g_variant_unref(ip);
	}
	GVariant *ns = g_variant_lookup_value(props, "Nameservers", G_VARIANT_TYPE("as"));
	if (ns) {
		const char **list = g_variant_get_strv(ns, NULL);
		char *j = g_strjoinv(", ", (char **)list);
		row_value(s, "Name servers (DNS)", j);
		g_free(j);
		g_free(list);
		g_variant_unref(ns);
	}
	GVariant *eth = g_variant_lookup_value(props, "Ethernet", G_VARIANT_TYPE("a{sv}"));
	if (eth) {
		const char *ifc = "", *mac = "";
		g_variant_lookup(eth, "Interface", "&s", &ifc);
		g_variant_lookup(eth, "Address", "&s", &mac);
		char *v = g_strdup_printf("%s  ·  %s", ifc, mac);
		row_value(s, "Device", v);
		g_free(v);
		g_variant_unref(eth);
	}
	gtk_widget_show_all(details);
}

static void refresh(void)
{
	loading = TRUE;
	box_clear(wifi_list);
	box_clear(wired_list);
	box_clear(details);
	GVariant *m = cm_call("/", "net.connman.Manager", "GetProperties", NULL, "(a{sv})");
	have_connman = m != NULL;
	gtk_widget_set_visible(net_status, !have_connman);
	if (!m) {
		loading = FALSE;
		return;
	}
	GVariant *mp;
	g_variant_get(m, "(@a{sv})", &mp);
	gboolean offline = FALSE;
	g_variant_lookup(mp, "OfflineMode", "b", &offline);
	switch_set_quiet(air_sw, offline);
	g_variant_unref(mp);
	g_variant_unref(m);

	gboolean have_wifi = FALSE, wifi_on = FALSE;
	GVariant *t = cm_call("/", "net.connman.Manager", "GetTechnologies", NULL, "(a(oa{sv}))");
	if (t) {
		GVariantIter *it;
		const char *p;
		GVariant *props;
		g_variant_get(t, "(a(oa{sv}))", &it);
		while (g_variant_iter_next(it, "(&o@a{sv})", &p, &props)) {
			const char *type = "";
			g_variant_lookup(props, "Type", "&s", &type);
			if (!strcmp(type, "wifi")) {
				have_wifi = TRUE;
				g_variant_lookup(props, "Powered", "b", &wifi_on);
			}
			g_variant_unref(props);
		}
		g_variant_iter_free(it);
		g_variant_unref(t);
	}
	gtk_widget_set_sensitive(wifi_sw, have_wifi);
	switch_set_quiet(wifi_sw, wifi_on);
	gtk_widget_set_sensitive(scan_button, wifi_on);

	GVariant *v = cm_call("/", "net.connman.Manager", "GetServices", NULL, "(a(oa{sv}))");
	int nwifi = 0, nwired = 0;
	gboolean hidden_shown = FALSE, details_done = FALSE;
	if (v) {
		GVariantIter *it;
		const char *p;
		GVariant *props;
		g_variant_get(v, "(a(oa{sv}))", &it);
		while (g_variant_iter_next(it, "(&o@a{sv})", &p, &props)) {
			const char *type = "", *name = "", *state = "idle";
			guchar strength = 0;
			gboolean fav = FALSE;
			g_variant_lookup(props, "Type", "&s", &type);
			g_variant_lookup(props, "Name", "&s", &name);
			g_variant_lookup(props, "State", "&s", &state);
			g_variant_lookup(props, "Strength", "y", &strength);
			g_variant_lookup(props, "Favorite", "b", &fav);
			gboolean connected = !strcmp(state, "online") || !strcmp(state, "ready");
			if (connected && !details_done) {
				add_details(*name ? name : type, props);
				details_done = TRUE;
			}
			if (!strcmp(type, "wifi")) {
				if (!*name) {
					if (hidden_shown) {
						g_variant_unref(props);
						continue;
					}
					hidden_shown = TRUE;
				}
				char sec[48] = "open";
				GVariant *sv = g_variant_lookup_value(props, "Security", G_VARIANT_TYPE("as"));
				if (sv) {
					const char **list = g_variant_get_strv(sv, NULL);
					for (int i = 0; list[i]; i++)
						if (strcmp(list[i], "none") && strcmp(list[i], "wps"))
							g_strlcpy(sec, !strcmp(list[i], "psk") ? "WPA2" : !strcmp(list[i], "ieee8021x") ? "enterprise"
									: list[i], sizeof sec);
					g_free(list);
					g_variant_unref(sv);
				}
				char *sub = g_strdup_printf("%s   %s%s%s", bars(strength), sec, *state_text(state) ? "   ·   " : "",
							    state_text(state));
				GtkWidget *btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
				if (fav)
					gtk_box_pack_start(GTK_BOX(btns), button_for("Forget", p, name, G_CALLBACK(service_forget)), FALSE, FALSE, 0);
				gtk_box_pack_start(GTK_BOX(btns), connected ? button_for("Disconnect", p, name, G_CALLBACK(service_disconnect))
									   : button_for("Connect", p, name, G_CALLBACK(service_connect)),
						   FALSE, FALSE, 0);
				GtkWidget *row = row_new(wifi_list, *name ? name : "Hidden network…", sub, btns);
				if (connected)
					gtk_style_context_add_class(gtk_widget_get_style_context(row), "strata-flash");
				g_free(sub);
				nwifi++;
			} else if (!strcmp(type, "ethernet")) {
				const char *st = *state_text(state) ? state_text(state) : "cable plugged in, not connected";
				row_new(wired_list, *name ? name : "Wired", st,
					connected ? button_for("Disconnect", p, name, G_CALLBACK(service_disconnect))
						  : button_for("Connect", p, name, G_CALLBACK(service_connect)));
				nwired++;
			}
			g_variant_unref(props);
		}
		g_variant_iter_free(it);
		g_variant_unref(v);
	}
	if (nwifi == 0)
		note_new(wifi_list, !have_wifi ? "No Wi-Fi adapter found." : wifi_on ? "No networks found yet." : "Wi-Fi is off.");
	if (nwired == 0)
		note_new(wired_list, "No cable connection.");
	gtk_widget_show_all(wifi_list);
	gtk_widget_show_all(wired_list);
	loading = FALSE;
}

static gboolean refresh_cb(gpointer d)
{
	(void)d;
	refresh_timer = 0;
	if (!strcmp(current_page_id(), "network"))
		refresh();
	return G_SOURCE_REMOVE;
}

static void cm_signal(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *sig,
		      GVariant *params, gpointer d)
{
	(void)c; (void)sender; (void)path; (void)iface; (void)sig; (void)params; (void)d;
	if (!refresh_timer)
		refresh_timer = g_timeout_add(400, refresh_cb, NULL);
}

static gboolean wifi_set(GtkSwitch *sw, gboolean on, gpointer d)
{
	(void)d;
	if (switch_setting(sw) || loading)
		return FALSE;
	cm_async("/net/connman/technology/wifi", "net.connman.Technology", "SetProperty",
		 g_variant_new("(sv)", "Powered", g_variant_new_boolean(on)), 10000, "Wi-Fi");
	return FALSE;
}

static gboolean air_set(GtkSwitch *sw, gboolean on, gpointer d)
{
	(void)d;
	if (switch_setting(sw) || loading)
		return FALSE;
	cm_async("/", "net.connman.Manager", "SetProperty", g_variant_new("(sv)", "OfflineMode", g_variant_new_boolean(on)),
		 10000, "Airplane mode");
	return FALSE;
}

static void scan_clicked(GtkButton *b, gpointer d)
{
	(void)b; (void)d;
	cm_async("/net/connman/technology/wifi", "net.connman.Technology", "Scan", NULL, 30000, "Search");
	toast("Searching for networks…");
}

GtkWidget *page_network(void)
{
	GtkWidget *p = page_new("NETWORK", NULL);
	GtkWidget *col = g_object_get_data(G_OBJECT(p), "strata-column");
	net_status = gtk_label_new("The network service (ConnMan) is not running.");
	gtk_style_context_add_class(gtk_widget_get_style_context(net_status), "strata-warn");
	gtk_label_set_xalign(GTK_LABEL(net_status), 0);
	gtk_widget_set_no_show_all(net_status, TRUE);
	gtk_box_pack_start(GTK_BOX(col), net_status, FALSE, FALSE, 6);
	GtkWidget *s = section_new(p, "WI-FI");
	wifi_sw = row_switch(s, "Wi-Fi", NULL, FALSE, wifi_set, NULL);
	scan_button = row_button(s, "Networks nearby", NULL, "Search again", scan_clicked, NULL);
	wifi_list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_pack_start(GTK_BOX(s), wifi_list, FALSE, FALSE, 0);
	air_sw = row_switch(s, "Airplane mode", "Turns off every radio: Wi-Fi, Bluetooth, mobile.", FALSE, air_set, NULL);
	s = section_new(p, "WIRED");
	wired_list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_pack_start(GTK_BOX(s), wired_list, FALSE, FALSE, 0);
	details = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_pack_start(GTK_BOX(col), details, FALSE, FALSE, 0);
	if (S.system_bus)
		sub_id = g_dbus_connection_signal_subscribe(S.system_bus, "net.connman", NULL, NULL, NULL, NULL,
							    G_DBUS_SIGNAL_FLAGS_NONE, cm_signal, NULL, NULL);
	return p;
}

void network_shown(void)
{
	refresh();
	if (have_connman && gtk_switch_get_active(GTK_SWITCH(wifi_sw)))
		cm_async("/net/connman/technology/wifi", "net.connman.Technology", "Scan", NULL, 30000, "Search");
	if (S.connect_path) {
		cm_async(S.connect_path, "net.connman.Service", "Connect", NULL, 120000, "Could not connect");
		g_clear_pointer(&S.connect_path, g_free);
	}
}

void network_hidden(void)
{
	if (refresh_timer)
		g_source_remove(refresh_timer);
	refresh_timer = 0;
}
