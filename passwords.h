#include <libsecret/secret.h>

static const SecretSchema login_schema = {
    .name = "me.hacktivis.Badwolf.Login",
    .attributes = {{"origin", SECRET_SCHEMA_ATTRIBUTE_STRING}, {NULL, 0}}
};

static void login_notice(GtkWindow *parent, const char *text)
{
    GtkWidget *msg = gtk_message_dialog_new(parent, GTK_DIALOG_DESTROY_WITH_PARENT,
        GTK_MESSAGE_INFO, GTK_BUTTONS_CLOSE, "%s", text);
    gtk_dialog_set_default_response(GTK_DIALOG(msg), GTK_RESPONSE_CLOSE);
    gtk_dialog_run(GTK_DIALOG(msg));
    gtk_widget_destroy(msg);
}

static void login_filled(GObject *obj, GAsyncResult *result, gpointer unused)
{
    (void)unused;
    JSCValue *ok = webkit_web_view_call_async_javascript_function_finish(
        WEBKIT_WEB_VIEW(obj), result, NULL);
    GtkWidget *top = gtk_widget_get_toplevel(GTK_WIDGET(obj));
    if ((!ok || !jsc_value_to_boolean(ok)) && GTK_IS_WINDOW(top))
        login_notice(GTK_WINDOW(top), "No matching login form. Check the site and open its sign-in page.");
    g_clear_object(&ok);
}

static void login_clicked(GtkButton *button, gpointer data)
{
    g_autoptr(WebKitWebView) view = g_object_ref(WEBKIT_WEB_VIEW(data));
    GtkWindow *parent = GTK_WINDOW(gtk_widget_get_toplevel(GTK_WIDGET(button)));
    const char *uri = webkit_web_view_get_uri(view);
    if (!uri || webkit_web_view_is_loading(view)) {
        login_notice(parent, "Wait for the login page to finish loading.");
        return;
    }
    WebKitSecurityOrigin *site = webkit_security_origin_new_for_uri(uri);
    g_autofree char *origin = webkit_security_origin_to_string(site);
    webkit_security_origin_unref(site);
    GTlsCertificate *cert = NULL;
    GTlsCertificateFlags errors = 0;
    if (!origin || !g_str_has_prefix(origin, "https://") ||
        !webkit_web_view_get_tls_info(view, &cert, &errors) || errors) {
        login_notice(parent, "Passwords require a trusted HTTPS page.");
        return;
    }
    g_autoptr(GError) err = NULL;
    char *saved = secret_password_lookup_sync(&login_schema, NULL, &err, "origin", origin, NULL);
    if (err) {
        login_notice(parent, err->message);
        return;
    }
    GtkWidget *dialog = gtk_dialog_new_with_buttons("BadWolf Passwords", parent,
        GTK_DIALOG_DESTROY_WITH_PARENT, "Cancel", GTK_RESPONSE_CANCEL,
        "Delete", 1, "Save", 2, "Fill", 3, NULL);
    GtkWidget *box = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(box), 14);
    gtk_box_set_spacing(GTK_BOX(box), 8);
    gtk_container_add(GTK_CONTAINER(box), gtk_label_new(origin));
    GtkWidget *user = gtk_entry_new(), *pass = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(user), "Username or email");
    gtk_entry_set_placeholder_text(GTK_ENTRY(pass), "Password");
    gtk_entry_set_visibility(GTK_ENTRY(pass), FALSE);
    gtk_entry_set_activates_default(GTK_ENTRY(user), TRUE);
    gtk_entry_set_activates_default(GTK_ENTRY(pass), TRUE);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), saved ? 3 : 2);
    gtk_container_add(GTK_CONTAINER(box), user);
    gtk_container_add(GTK_CONTAINER(box), pass);
    gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog), 1, saved != NULL);
    if (saved) {
        GVariant *pair = g_variant_parse(G_VARIANT_TYPE("(ss)"), saved, NULL, NULL, NULL);
        if (pair) {
            const char *u, *p;
            g_variant_get(pair, "(&s&s)", &u, &p);
            gtk_entry_set_text(GTK_ENTRY(user), u);
            gtk_entry_set_text(GTK_ENTRY(pass), p);
            g_variant_unref(pair);
        }
        secret_password_free(saved);
    }
    gtk_widget_show_all(dialog);
    int action = gtk_dialog_run(GTK_DIALOG(dialog));
    if (action == GTK_RESPONSE_NONE) return;
    const char *u = gtk_entry_get_text(GTK_ENTRY(user)), *p = gtk_entry_get_text(GTK_ENTRY(pass));
    if (action == 1) {
        GtkWidget *confirm = gtk_message_dialog_new(GTK_WINDOW(dialog), GTK_DIALOG_DESTROY_WITH_PARENT,
            GTK_MESSAGE_QUESTION, GTK_BUTTONS_YES_NO, "Delete the saved login for %s?", origin);
        gtk_dialog_set_default_response(GTK_DIALOG(confirm), GTK_RESPONSE_NO);
        int answer = gtk_dialog_run(GTK_DIALOG(confirm));
        gtk_widget_destroy(confirm);
        if (answer == GTK_RESPONSE_YES)
            secret_password_clear_sync(&login_schema, NULL, &err, "origin", origin, NULL);
    } else if ((action == 2 || action == 3) && !*p) {
        login_notice(parent, "Password is empty. Nothing was saved or filled.");
    } else if (action == 2) {
        g_autofree char *label = g_strconcat("BadWolf — ", origin, NULL);
        g_autoptr(GVariant) pair = g_variant_ref_sink(g_variant_new("(ss)", u, p));
        char *value = g_variant_print(pair, FALSE);
        secret_password_store_sync(&login_schema, SECRET_COLLECTION_DEFAULT, label,
            value, NULL, &err, "origin", origin, NULL);
        secret_password_free(value);
    } else if (action == 3) {
        GVariantBuilder args;
        g_variant_builder_init(&args, G_VARIANT_TYPE_VARDICT);
        g_variant_builder_add(&args, "{sv}", "site", g_variant_new_string(origin));
        g_variant_builder_add(&args, "{sv}", "user", g_variant_new_string(u));
        g_variant_builder_add(&args, "{sv}", "pass", g_variant_new_string(p));
        webkit_web_view_call_async_javascript_function(view,
            "if(location.origin!==site || !isSecureContext) return false;"
            "const visible=e=>e.getClientRects().length && !e.disabled && !e.readOnly;"
            "const fields=[...document.querySelectorAll('input[type=password]')].filter(visible);"
            "if(fields.length!==1 || fields[0].autocomplete==='new-password') return false;"
            "const pw=fields[0], form=pw.form;"
            "if(form && new URL(form.action,location.href).origin!==site) return false;"
            "const name=[...(form||document).querySelectorAll('input')].find(e=>"
            "['email','text','tel'].includes(e.type) && visible(e));"
            "function set(e,v){e.value=v; for(const t of ['input','change'])"
            "e.dispatchEvent(new Event(t,{bubbles:true}));}"
            "if(name && user) set(name,user); set(pw,pass); return true;",
            -1, g_variant_builder_end(&args), "badwolf-passwords", NULL, NULL, login_filled, NULL);
    }
    gtk_widget_destroy(dialog);
    if (err) login_notice(parent, err->message);
}
