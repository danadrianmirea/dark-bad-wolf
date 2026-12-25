#include <libsecret/secret.h>

static const SecretSchema login_schema = {
    .name = "me.hacktivis.Badwolf.Login",
    .attributes = {{"origin", SECRET_SCHEMA_ATTRIBUTE_STRING}, {NULL, 0}}
};

static const SecretSchema autofill_schema = {
    .name = "me.hacktivis.Badwolf.Form",
    .attributes = {{"origin", SECRET_SCHEMA_ATTRIBUTE_STRING},
                   {"path", SECRET_SCHEMA_ATTRIBUTE_STRING}, {NULL, 0}}
};

/* The path attribute stays in the schema for existing keyring entries. */
#define AUTOFILL_SITE_SCOPE "/"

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
    g_autofree char *uri = g_strdup(webkit_web_view_get_uri(view));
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
        "Delete", 1, "Save", 2, "Fill", 3, "Forget Form Data", 4, NULL);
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
    } else if (action == 4) {
        GtkWidget *confirm = gtk_message_dialog_new(GTK_WINDOW(dialog), GTK_DIALOG_DESTROY_WITH_PARENT,
            GTK_MESSAGE_QUESTION, GTK_BUTTONS_YES_NO, "Forget saved form data for this site?");
        gtk_dialog_set_default_response(GTK_DIALOG(confirm), GTK_RESPONSE_NO);
        if (gtk_dialog_run(GTK_DIALOG(confirm)) == GTK_RESPONSE_YES)
            secret_password_clear_sync(&autofill_schema, NULL, &err, "origin", origin, NULL);
        gtk_widget_destroy(confirm);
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

typedef char AutofillSecret;
G_DEFINE_AUTOPTR_CLEANUP_FUNC(AutofillSecret, secret_password_free)

struct AutofillView {
    WebKitUserContentManager *manager;
    char *channel;
    char *identifier;
    char *token;
    char *origin;
    char *path;
};

struct AutofillSave {
    char *origin;
    char *value;
};

static void autofill_save_free(gpointer data, GClosure *closure)
{
    (void)closure;
    struct AutofillSave *save = data;
    g_free(save->origin);
    secret_password_free(save->value);
    g_free(save);
}

static gboolean autofill_store_fields(const char *origin, GVariant *updates, GError **error)
{
    g_autoptr(AutofillSecret) old = secret_password_lookup_sync(&autofill_schema, NULL, error,
        "origin", origin, "path", AUTOFILL_SITE_SCOPE, NULL);
    if (*error) return FALSE;
    g_autoptr(GVariant) saved = old ?
        g_variant_parse(G_VARIANT_TYPE("a{ss}"), old, NULL, NULL, error) : NULL;
    if (*error) return FALSE;
    GVariantBuilder merged;
    g_variant_builder_init(&merged, G_VARIANT_TYPE("a{ss}"));
    GVariantIter iter;
    const char *key, *value, *replacement;
    gboolean changed = FALSE;
    if (saved) {
        g_variant_iter_init(&iter, saved);
        while (g_variant_iter_next(&iter, "{&s&s}", &key, &value))
            if (!g_variant_lookup(updates, key, "&s", &replacement))
                g_variant_builder_add(&merged, "{ss}", key, value);
    }
    g_variant_iter_init(&iter, updates);
    while (g_variant_iter_next(&iter, "{&s&s}", &key, &value)) {
        const char *previous = NULL;
        if (!saved || !g_variant_lookup(saved, key, "&s", &previous) || strcmp(value, previous) != 0)
            changed = TRUE;
        g_variant_builder_add(&merged, "{ss}", key, value);
    }
    g_autoptr(GVariant) fields = g_variant_ref_sink(g_variant_builder_end(&merged));
    if (!changed) return TRUE;
    g_autofree char *label = g_strconcat("BadWolf form — ", origin, NULL);
    g_autoptr(AutofillSecret) text = g_variant_print(fields, FALSE);
    return secret_password_store_sync(&autofill_schema, SECRET_COLLECTION_DEFAULT, label,
        text, NULL, error, "origin", origin, "path", AUTOFILL_SITE_SCOPE, NULL);
}

static void autofill_save_response(GtkDialog *dialog, gint response, gpointer data)
{
    struct AutofillSave *save = data;
    if (response == GTK_RESPONSE_ACCEPT) {
        g_autoptr(GError) error = NULL;
        g_autoptr(GVariant) fields = g_variant_parse(G_VARIANT_TYPE("a{ss}"), save->value, NULL, NULL, &error);
        if (!fields || !autofill_store_fields(save->origin, fields, &error))
            login_notice(GTK_WINDOW(dialog), error ? error->message : "Could not save form data.");
    }
    gtk_widget_destroy(GTK_WIDGET(dialog));
}

static void autofill_message(WebKitUserContentManager *manager, WebKitJavascriptResult *result,
                             WebKitWebView *view)
{
    (void)manager;
    struct AutofillView *state = g_object_get_data(G_OBJECT(view), "autofill-view");
    if (!state || !state->token) return;
    JSCValue *message = webkit_javascript_result_get_js_value(result);
    if (!jsc_value_is_object(message)) return;
    g_autoptr(JSCValue) token = jsc_value_object_get_property(message, "token");
    if (!jsc_value_is_string(token)) return;
    g_autofree char *received = jsc_value_to_string(token);
    if (g_strcmp0(state->token, received) != 0) return;
    gboolean google = g_strcmp0(state->origin, "https://accounts.google.com") == 0;
    g_autoptr(JSCValue) identifier = jsc_value_object_get_property(message, "identifier");
    if (jsc_value_is_string(identifier)) {
        g_autofree char *value = jsc_value_to_string(identifier);
        if (value && *value && strlen(value) <= 1024) {
            g_free(state->identifier);
            state->identifier = g_strdup(value);
            GVariantBuilder fields;
            g_variant_builder_init(&fields, G_VARIANT_TYPE("a{ss}"));
            g_variant_builder_add(&fields, "{ss}", google ? "google-last-user" : "site-last-user", value);
            g_autoptr(GVariant) update = g_variant_ref_sink(g_variant_builder_end(&fields));
            g_autoptr(GError) error = NULL;
            if (!autofill_store_fields(state->origin, update, &error))
                g_warning("Could not remember the username: %s", error ? error->message : "keyring unavailable");
        }
        return;
    }
    g_autoptr(JSCValue) values = jsc_value_object_get_property(message, "values");
    if (!jsc_value_is_object(values)) return;
    g_auto(GStrv) keys = jsc_value_object_enumerate_properties(values);
    if (!keys || !keys[0] || g_strv_length(keys) > 40) return;
    GVariantBuilder fields;
    g_variant_builder_init(&fields, G_VARIANT_TYPE("a{ss}"));
    for (gchar **key = keys; *key; key++) {
        g_autoptr(JSCValue) field = jsc_value_object_get_property(values, *key);
        g_autofree char *value = jsc_value_is_string(field) ? jsc_value_to_string(field) : NULL;
        if (value && strlen(value) <= 16384 && strlen(*key) <= 4096)
            g_variant_builder_add(&fields, "{ss}", *key, value);
    }
    g_autoptr(GVariant) submitted = g_variant_ref_sink(g_variant_builder_end(&fields));
    if (!g_variant_n_children(submitted)) return;
    GtkWidget *top = gtk_widget_get_toplevel(GTK_WIDGET(view));
    if (!GTK_IS_WINDOW(top) || !gtk_widget_get_mapped(GTK_WIDGET(view))) return;
    struct AutofillSave *save = g_new0(struct AutofillSave, 1);
    save->origin = g_strdup(state->origin);
    save->value = g_variant_print(submitted, FALSE);
    GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(top), GTK_DIALOG_DESTROY_WITH_PARENT,
        GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "Save form data for %s?", save->origin);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog),
        "The desktop keyring will store the submitted values for automatic filling on matching forms on this site.");
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), "_Not Now", GTK_RESPONSE_CANCEL,
                           "_Save", GTK_RESPONSE_ACCEPT, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
    g_signal_connect_data(dialog, "response", G_CALLBACK(autofill_save_response), save,
                          autofill_save_free, 0);
    gtk_widget_show(dialog);
}

static void autofill_lookup_finished(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    GTask *task = G_TASK(data);
    WebKitWebView *view = WEBKIT_WEB_VIEW(g_task_get_source_object(task));
    const char *token = g_task_get_task_data(task);
    g_autoptr(AutofillSecret) serialized = secret_password_lookup_finish(result, NULL);
    struct AutofillView *state = g_object_get_data(G_OBJECT(view), "autofill-view");
    if (!state || g_strcmp0(state->token, token) != 0 ||
        !GTK_IS_WINDOW(gtk_widget_get_toplevel(GTK_WIDGET(view)))) {
        g_object_unref(task);
        return;
    }
    g_autoptr(GVariant) saved = serialized ?
        g_variant_parse(G_VARIANT_TYPE("a{ss}"), serialized, NULL, NULL, NULL) : NULL;
    g_autoptr(AutofillSecret) page_text = strcmp(state->path, AUTOFILL_SITE_SCOPE) != 0 ?
        secret_password_lookup_sync(&autofill_schema, NULL, NULL,
            "origin", state->origin, "path", state->path, NULL) : NULL;
    g_autoptr(GVariant) page_fields = page_text ?
        g_variant_parse(G_VARIANT_TYPE("a{ss}"), page_text, NULL, NULL, NULL) : NULL;
    g_autoptr(AutofillSecret) legacy = secret_password_lookup_sync(&login_schema, NULL, NULL,
                                                         "origin", state->origin, NULL);
    g_autoptr(GVariant) pair = legacy ?
        g_variant_parse(G_VARIANT_TYPE("(ss)"), legacy, NULL, NULL, NULL) : NULL;
    const char *user = "", *pass = "";
    if (pair) g_variant_get(pair, "(&s&s)", &user, &pass);

    static const char script[] = {
#include "autofill.inc"
        , 0
    };
    GVariantBuilder args;
    g_variant_builder_init(&args, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&args, "{sv}", "site", g_variant_new_string(state->origin));
    g_variant_builder_add(&args, "{sv}", "path", g_variant_new_string(state->path));
    g_variant_builder_add(&args, "{sv}", "token", g_variant_new_string(token));
    g_variant_builder_add(&args, "{sv}", "channel", g_variant_new_string(state->channel));
    g_variant_builder_add(&args, "{sv}", "pendingIdentifier",
                          g_variant_new_string(state->identifier ? state->identifier : ""));
    g_variant_builder_add(&args, "{sv}", "legacyUser", g_variant_new_string(user));
    g_variant_builder_add(&args, "{sv}", "legacyPass", g_variant_new_string(pass));
    /* WebKit passes a{sv} dictionaries to JavaScript as objects. */
    GVariantBuilder values;
    g_variant_builder_init(&values, G_VARIANT_TYPE_VARDICT);
    if (page_fields) {
        GVariantIter iter;
        const char *key, *value, *existing;
        g_variant_iter_init(&iter, page_fields);
        while (g_variant_iter_next(&iter, "{&s&s}", &key, &value))
            if (!saved || !g_variant_lookup(saved, key, "&s", &existing))
                g_variant_builder_add(&values, "{sv}", key, g_variant_new_string(value));
    }
    if (saved) {
        GVariantIter iter;
        const char *key, *value;
        g_variant_iter_init(&iter, saved);
        while (g_variant_iter_next(&iter, "{&s&s}", &key, &value))
            g_variant_builder_add(&values, "{sv}", key, g_variant_new_string(value));
    }
    g_variant_builder_add(&args, "{sv}", "saved", g_variant_builder_end(&values));
    webkit_web_view_call_async_javascript_function(view, script, -1,
        g_variant_builder_end(&args), "badwolf-autofill", NULL, NULL, NULL, NULL);
    g_object_unref(task);
}

static void autofill_load_changed(WebKitWebView *view, WebKitLoadEvent event, gpointer data)
{
    struct AutofillView *state = data;
    if (event == WEBKIT_LOAD_COMMITTED) g_clear_pointer(&state->token, g_free);
    if (event != WEBKIT_LOAD_FINISHED) return;
    const char *uri = webkit_web_view_get_uri(view);
    if (!uri || !g_str_has_prefix(uri, "https://")) return;
    GTlsCertificate *cert = NULL;
    GTlsCertificateFlags errors = 0;
    if (!webkit_web_view_get_tls_info(view, &cert, &errors) || errors) return;
    g_autoptr(GUri) parsed = g_uri_parse(uri, G_URI_FLAGS_ENCODED, NULL);
    if (!parsed) return;
    WebKitSecurityOrigin *site = webkit_security_origin_new_for_uri(uri);
    g_free(state->origin);
    state->origin = webkit_security_origin_to_string(site);
    webkit_security_origin_unref(site);
    if (!state->origin) return;
    g_free(state->path);
    const gchar *path = g_uri_get_path(parsed);
    state->path = g_strdup(path && *path ? path : AUTOFILL_SITE_SCOPE);
    if (g_strcmp0(state->origin, "https://accounts.google.com") != 0)
        g_clear_pointer(&state->identifier, g_free);
    g_free(state->token);
    state->token = g_uuid_string_random();
    GTask *task = g_task_new(view, NULL, NULL, NULL);
    g_task_set_task_data(task, g_strdup(state->token), g_free);
    secret_password_lookup(&autofill_schema, NULL, autofill_lookup_finished, task,
                           "origin", state->origin, "path", AUTOFILL_SITE_SCOPE, NULL);
}

static void autofill_view_free(gpointer data)
{
    struct AutofillView *state = data;
    webkit_user_content_manager_unregister_script_message_handler_in_world(
        state->manager, state->channel, "badwolf-autofill");
    g_object_unref(state->manager);
    g_free(state->channel);
    g_free(state->identifier);
    g_free(state->token);
    g_free(state->origin);
    g_free(state->path);
    g_free(state);
}

static void autofill_attach(WebKitWebView *view)
{
    struct AutofillView *state = g_new0(struct AutofillView, 1);
    state->manager = g_object_ref(webkit_web_view_get_user_content_manager(view));
    g_autofree char *id = g_uuid_string_random();
    state->channel = g_strconcat("form_", id, NULL);
    if (!webkit_user_content_manager_register_script_message_handler_in_world(
            state->manager, state->channel, "badwolf-autofill")) {
        autofill_view_free(state);
        return;
    }
    g_autofree char *signal = g_strconcat("script-message-received::", state->channel, NULL);
    g_signal_connect_object(state->manager, signal, G_CALLBACK(autofill_message), view, 0);
    g_object_set_data_full(G_OBJECT(view), "autofill-view", state, autofill_view_free);
    g_signal_connect(view, "load-changed", G_CALLBACK(autofill_load_changed), state);
}
