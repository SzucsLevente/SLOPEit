// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 02 BLUETOOTH, through BlueZ's D-Bus API (org.bluez). BlueZ is not in the
 * default system (its daemon costs memory every machine would pay for);
 * the page offers to install it. While Settings runs it is the pairing
 * agent, so keyboards (type a passkey) and phones (confirm a number) pair.
 */
#include <string.h>

#include "settings.h"

#define BT_AGENT "/org/strata/settings/bt_agent"

static GtkWidget *bt_box;
static char adapter[128];
static guint bt_sub, bt_timer, bt_agent_obj;
static gboolean discovering, bt_loading;
static GtkWidget *code_dialog; /* shows a passkey the user types on the device */

static GVariant *bt_call(const char *path, const char *iface, const char *method, GVariant *args, const char *type)
{
	return g_dbus_connection_call_sync(S.system_bus, "org.bluez", path, iface, method, args,
					   type ? G_VARIANT_TYPE(type) : NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
}

static void bt_done(GObject *src, GAsyncResult *res, gpointer what)
{
	GError *e = NULL;
	GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &e);
	if (code_dialog) {
		gtk_widget_destroy(code_dialog);
		code_dialog = NULL;
	}
	if (v) {
		g_variant_unref(v);
		return;
	}
	if (!strstr(e->message, "AlreadyExists") && !strstr(e->message, "Canceled"))
		toast("%s: %s", (const char *)what, strstr(e->message, "AuthenticationFailed") ? "the code did not match"
						   : strstr(e->message, "Page Timeout") || strstr(e->message, "page-timeout")
						   ? "the device did not answer (is it on and nearby?)" : e->message);
	g_error_free(e);
}

static void bt_async(const char *path, const char *iface, const char *method, GVariant *args, const char *what)
{
	g_dbus_connection_call(S.system_bus, "org.bluez", path, iface, method, args, NULL, G_DBUS_CALL_FLAGS_NONE, 60000,
			       NULL, bt_done, (gpointer)what);
}

static void set_prop(const char *path, const char *iface, const char *prop, GVariant *value)
{
	g_dbus_connection_call(S.system_bus, "org.bluez", path, "org.freedesktop.DBus.Properties", "Set",
			       g_variant_new("(ssv)", iface, prop, value), NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, bt_done,
			       "Bluetooth");
}

/* ------------------------------------------------------------------ agent */

static const char bt_agent_xml[] =
	"<node><interface name='org.bluez.Agent1'>"
	"<method name='Release'/>"
	"<method name='RequestPinCode'><arg type='o' direction='in'/><arg type='s' direction='out'/></method>"
	"<method name='DisplayPinCode'><arg type='o' direction='in'/><arg type='s' direction='in'/></method>"
	"<method name='RequestPasskey'><arg type='o' direction='in'/><arg type='u' direction='out'/></method>"
	"<method name='DisplayPasskey'><arg type='o' direction='in'/><arg type='u' direction='in'/><arg type='q' direction='in'/></method>"
	"<method name='RequestConfirmation'><arg type='o' direction='in'/><arg type='u' direction='in'/></method>"
	"<method name='RequestAuthorization'><arg type='o' direction='in'/></method>"
	"<method name='AuthorizeService'><arg type='o' direction='in'/><arg type='s' direction='in'/></method>"
	"<method name='Cancel'/>"
	"</interface></node>";

static char *device_name(const char *path)
{
	GVariant *v = bt_call(path, "org.freedesktop.DBus.Properties", "Get", g_variant_new("(ss)", "org.bluez.Device1", "Alias"),
			      "(v)");
	char *n = NULL;
	if (v) {
		GVariant *inner;
		g_variant_get(v, "(v)", &inner);
		n = g_variant_dup_string(inner, NULL);
		g_variant_unref(inner);
		g_variant_unref(v);
	}
	return n ? n : g_strdup("the device");
}

static void show_code(const char *dev, const char *code)
{
	if (code_dialog)
		gtk_widget_destroy(code_dialog);
	code_dialog = gtk_message_dialog_new(S.win, GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_INFO, GTK_BUTTONS_NONE,
					     "Type %s on %s", code, dev);
	gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(code_dialog), "Then press Enter on it.");
	gtk_widget_show(code_dialog);
}

static void bt_agent_method(GDBusConnection *c, const char *sender, const char *path, const char *iface,
			    const char *method, GVariant *params, GDBusMethodInvocation *inv, gpointer d)
{
	(void)c; (void)sender; (void)path; (void)iface; (void)d;
	const char *dev = NULL;
	if (g_variant_n_children(params) > 0)
		g_variant_get_child(params, 0, "&o", &dev);
	char *name = dev ? device_name(dev) : NULL;
	if (!strcmp(method, "RequestPinCode") || !strcmp(method, "RequestPasskey")) {
		const char *lbl[] = { "Code" };
		char *v[1] = { NULL };
		char *t = g_strdup_printf("Enter the code shown on %s (often 0000 or 1234 for older devices).", name);
		if (form_dialog("Pair", t, "Pair", 1, lbl, NULL, NULL, v) && v[0] && *v[0]) {
			if (!strcmp(method, "RequestPinCode"))
				g_dbus_method_invocation_return_value(inv, g_variant_new("(s)", v[0]));
			else
				g_dbus_method_invocation_return_value(inv, g_variant_new("(u)", (guint32)strtoul(v[0], NULL, 10)));
		} else
			g_dbus_method_invocation_return_dbus_error(inv, "org.bluez.Error.Canceled", "Cancelled");
		g_free(v[0]);
		g_free(t);
	} else if (!strcmp(method, "DisplayPinCode")) {
		const char *pin;
		g_variant_get(params, "(&o&s)", &dev, &pin);
		show_code(name, pin);
		g_dbus_method_invocation_return_value(inv, NULL);
	} else if (!strcmp(method, "DisplayPasskey")) {
		guint32 key;
		guint16 entered;
		g_variant_get(params, "(&ouq)", &dev, &key, &entered);
		char code[16];
		snprintf(code, sizeof code, "%06u", key);
		if (!code_dialog || entered == 0)
			show_code(name, code);
		g_dbus_method_invocation_return_value(inv, NULL);
	} else if (!strcmp(method, "RequestConfirmation")) {
		guint32 key;
		g_variant_get(params, "(&ou)", &dev, &key);
		char t[160];
		snprintf(t, sizeof t, "Does %s show %06u?", name, key);
		if (confirm(t, "Pair only when both show the same number.", "Same number"))
			g_dbus_method_invocation_return_value(inv, NULL);
		else
			g_dbus_method_invocation_return_dbus_error(inv, "org.bluez.Error.Rejected", "Rejected");
	} else if (!strcmp(method, "RequestAuthorization") || !strcmp(method, "AuthorizeService")) {
		/* Paired devices reconnecting (a headset): allow. Unknown ones ask. */
		char t[200];
		snprintf(t, sizeof t, "Allow %s to connect?", name);
		if (!strcmp(method, "AuthorizeService") || confirm(t, "It asked to pair with this computer.", "Allow"))
			g_dbus_method_invocation_return_value(inv, NULL);
		else
			g_dbus_method_invocation_return_dbus_error(inv, "org.bluez.Error.Rejected", "Rejected");
	} else {
		if (code_dialog) {
			gtk_widget_destroy(code_dialog);
			code_dialog = NULL;
		}
		g_dbus_method_invocation_return_value(inv, NULL);
	}
	g_free(name);
}

static const GDBusInterfaceVTable bt_agent_vtable = { bt_agent_method, NULL, NULL, { 0 } };

static void agent_register(void)
{
	if (bt_agent_obj)
		return;
	GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(bt_agent_xml, NULL);
	bt_agent_obj = g_dbus_connection_register_object(S.system_bus, BT_AGENT, info->interfaces[0], &bt_agent_vtable,
							 NULL, NULL, NULL);
	g_dbus_node_info_unref(info);
	GVariant *v = bt_call("/org/bluez", "org.bluez.AgentManager1", "RegisterAgent",
			      g_variant_new("(os)", BT_AGENT, "KeyboardDisplay"), NULL);
	if (v)
		g_variant_unref(v);
	v = bt_call("/org/bluez", "org.bluez.AgentManager1", "RequestDefaultAgent", g_variant_new("(o)", BT_AGENT), NULL);
	if (v)
		g_variant_unref(v);
}

/* ------------------------------------------------------------------- page */

static void device_action(GtkButton *b, gpointer action)
{
	const char *path = g_object_get_data(G_OBJECT(b), "strata-path");
	if (!strcmp(action, "pair")) {
		/* Pair, trust (reconnects without asking), connect. */
		bt_async(path, "org.bluez.Device1", "Pair", NULL, "Pairing");
		set_prop(path, "org.bluez.Device1", "Trusted", g_variant_new_boolean(TRUE));
		gtk_button_set_label(b, "pairing…");
		gtk_widget_set_sensitive(GTK_WIDGET(b), FALSE);
	} else if (!strcmp(action, "connect")) {
		bt_async(path, "org.bluez.Device1", "Connect", NULL, "Connecting");
		gtk_button_set_label(b, "connecting…");
		gtk_widget_set_sensitive(GTK_WIDGET(b), FALSE);
	} else if (!strcmp(action, "disconnect")) {
		bt_async(path, "org.bluez.Device1", "Disconnect", NULL, "Disconnecting");
	} else if (!strcmp(action, "remove")) {
		if (confirm("Remove this device?", "It has to be paired again to be used.", "Remove"))
			bt_async(adapter, "org.bluez.Adapter1", "RemoveDevice", g_variant_new("(o)", path), "Removing");
	}
}

static GtkWidget *dev_button(const char *label, const char *path, const char *action)
{
	GtkWidget *b = gtk_button_new_with_label(label);
	g_object_set_data_full(G_OBJECT(b), "strata-path", g_strdup(path), g_free);
	g_signal_connect(b, "clicked", G_CALLBACK(device_action), (gpointer)action);
	return b;
}

static gboolean power_set(GtkSwitch *sw, gboolean on, gpointer prop)
{
	if (switch_setting(sw) || bt_loading)
		return FALSE;
	set_prop(adapter, "org.bluez.Adapter1", prop, g_variant_new_boolean(on));
	return FALSE;
}

static void bt_installed(gboolean ok, gpointer d)
{
	(void)d;
	if (ok)
		bluetooth_shown();
}

static void bt_install(GtkButton *b, gpointer d)
{
	(void)b; (void)d;
	static const char *const pk[] = { "bluez", NULL };
	install_packages("Bluetooth", pk, bt_installed, NULL);
}

static const char *kind(const char *icon)
{
	if (!icon) return "device";
	if (strstr(icon, "audio") || strstr(icon, "headset") || strstr(icon, "headphone")) return "headphones or speaker";
	if (strstr(icon, "keyboard")) return "keyboard";
	if (strstr(icon, "mouse")) return "mouse";
	if (strstr(icon, "phone")) return "phone";
	if (strstr(icon, "computer")) return "computer";
	if (strstr(icon, "printer")) return "printer";
	return "device";
}

static void bt_refresh(void)
{
	bt_loading = TRUE;
	box_clear(bt_box);
	GtkWidget *s = section_new(bt_box, "BLUETOOTH");
	GVariant *objs = S.system_bus ? bt_call("/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", NULL,
						"(a{oa{sa{sv}}})") : NULL;
	if (!objs) {
		gboolean installed = g_file_test("/usr/libexec/bluetooth/bluetoothd", G_FILE_TEST_EXISTS) ||
				     program_exists("bluetoothctl");
		if (installed)
			note_new(s, "The Bluetooth service is not running. Restart the computer after installing it.");
		else
			row_button(s, "Bluetooth is not installed", "Headsets, mice, keyboards and phones need it (about 4 MB of memory).",
				   "Install", bt_install, NULL);
		gtk_widget_show_all(bt_box);
		bt_loading = FALSE;
		return;
	}
	adapter[0] = '\0';
	gboolean powered = FALSE, visible = FALSE;
	const char *aname = "";
	GVariantIter *it;
	const char *path;
	GVariant *ifaces;
	g_variant_get(objs, "(a{oa{sa{sv}}})", &it);
	GtkWidget *mine = NULL, *near = NULL;
	int nmine = 0, nnear = 0;
	/* Two passes: the adapter first, then its devices. */
	while (g_variant_iter_next(it, "{&o@a{sa{sv}}}", &path, &ifaces)) {
		GVariant *a = g_variant_lookup_value(ifaces, "org.bluez.Adapter1", G_VARIANT_TYPE("a{sv}"));
		if (a && !adapter[0]) {
			g_strlcpy(adapter, path, sizeof adapter);
			g_variant_lookup(a, "Powered", "b", &powered);
			g_variant_lookup(a, "Discoverable", "b", &visible);
			g_variant_lookup(a, "Discovering", "b", &discovering);
			g_variant_lookup(a, "Alias", "&s", &aname);
		}
		if (a)
			g_variant_unref(a);
		g_variant_unref(ifaces);
	}
	g_variant_iter_free(it);
	if (!adapter[0]) {
		note_new(s, "No Bluetooth adapter found in this computer.");
		g_variant_unref(objs);
		gtk_widget_show_all(bt_box);
		bt_loading = FALSE;
		return;
	}
	row_switch(s, "Bluetooth", NULL, powered, power_set, "Powered");
	char *vs = g_strdup_printf("Other devices see this computer as “%s” while this page is open.", aname);
	row_switch(s, "Visible to other devices", vs, visible, power_set, "Discoverable");
	g_free(vs);
	if (powered) {
		mine = section_new(bt_box, "MY DEVICES");
		near = section_new(bt_box, discovering ? "NEARBY  ·  searching" : "NEARBY");
		g_variant_get(objs, "(a{oa{sa{sv}}})", &it);
		while (g_variant_iter_next(it, "{&o@a{sa{sv}}}", &path, &ifaces)) {
			GVariant *dv = g_variant_lookup_value(ifaces, "org.bluez.Device1", G_VARIANT_TYPE("a{sv}"));
			if (dv && g_str_has_prefix(path, adapter)) {
				const char *alias = "", *icon = NULL;
				gboolean paired = FALSE, connected = FALSE;
				gint16 rssi = 0;
				g_variant_lookup(dv, "Alias", "&s", &alias);
				g_variant_lookup(dv, "Icon", "&s", &icon);
				g_variant_lookup(dv, "Paired", "b", &paired);
				g_variant_lookup(dv, "Connected", "b", &connected);
				gboolean has_rssi = g_variant_lookup(dv, "RSSI", "n", &rssi);
				if (paired) {
					GtkWidget *btn = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
					gtk_box_pack_start(GTK_BOX(btn), dev_button("Remove", path, "remove"), FALSE, FALSE, 0);
					gtk_box_pack_start(GTK_BOX(btn), connected ? dev_button("Disconnect", path, "disconnect")
										   : dev_button("Connect", path, "connect"),
							   FALSE, FALSE, 0);
					char *sub = g_strdup_printf("%s  ·  %s", kind(icon), connected ? "connected" : "not connected");
					row_new(mine, alias, sub, btn);
					g_free(sub);
					nmine++;
				} else if (has_rssi) { /* seen in this search */
					row_new(near, alias, kind(icon), dev_button("Pair", path, "pair"));
					nnear++;
				}
			}
			if (dv)
				g_variant_unref(dv);
			g_variant_unref(ifaces);
		}
		g_variant_iter_free(it);
		if (!nmine)
			note_new(mine, "None yet.");
		if (!nnear)
			note_new(near, "Put the device into pairing mode (often: hold its power or Bluetooth button) and keep it close.");
	}
	g_variant_unref(objs);
	gtk_widget_show_all(bt_box);
	bt_loading = FALSE;
}

static gboolean bt_refresh_cb(gpointer d)
{
	(void)d;
	bt_timer = 0;
	if (!strcmp(current_page_id(), "bluetooth"))
		bt_refresh();
	return G_SOURCE_REMOVE;
}

static void bt_signal(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *sig,
		      GVariant *params, gpointer d)
{
	(void)c; (void)sender; (void)path; (void)iface; (void)sig; (void)params; (void)d;
	if (!bt_timer)
		bt_timer = g_timeout_add(500, bt_refresh_cb, NULL);
}

GtkWidget *page_bluetooth(void)
{
	GtkWidget *p = page_new("BLUETOOTH", NULL);
	GtkWidget *col = g_object_get_data(G_OBJECT(p), "strata-column");
	bt_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_pack_start(GTK_BOX(col), bt_box, FALSE, FALSE, 0);
	search_add("Pair a device", "bluetooth headset mouse keyboard speaker", bt_box);
	return p;
}

void bluetooth_shown(void)
{
	if (!S.system_bus) {
		bt_refresh();
		return;
	}
	if (!bt_sub)
		bt_sub = g_dbus_connection_signal_subscribe(S.system_bus, "org.bluez", NULL, NULL, NULL, NULL,
							    G_DBUS_SIGNAL_FLAGS_NONE, bt_signal, NULL, NULL);
	bt_refresh();
	if (adapter[0]) {
		agent_register();
		gboolean powered = FALSE;
		GVariant *v = bt_call(adapter, "org.freedesktop.DBus.Properties", "Get",
				      g_variant_new("(ss)", "org.bluez.Adapter1", "Powered"), "(v)");
		if (v) {
			GVariant *inner;
			g_variant_get(v, "(v)", &inner);
			powered = g_variant_get_boolean(inner);
			g_variant_unref(inner);
			g_variant_unref(v);
		}
		/* Search only while the page is open (radio time costs battery). */
		if (powered && !discovering)
			g_dbus_connection_call(S.system_bus, "org.bluez", adapter, "org.bluez.Adapter1", "StartDiscovery", NULL,
					       NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL, NULL);
	}
}

void bluetooth_hidden(void)
{
	if (adapter[0] && S.system_bus) {
		g_dbus_connection_call(S.system_bus, "org.bluez", adapter, "org.bluez.Adapter1", "StopDiscovery", NULL, NULL,
				       G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL, NULL);
		set_prop(adapter, "org.bluez.Adapter1", "Discoverable", g_variant_new_boolean(FALSE));
	}
}
