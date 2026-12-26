// BadWolf: Minimalist and privacy-oriented WebKitGTK+ browser
// Copyright © 2019-2021 Badwolf Authors <https://hacktivis.me/projects/badwolf>
// SPDX-License-Identifier: BSD-3-Clause

#include "badwolf.h"
#include "passwords.h"

#include "bookmarks.h"
#include "config.h"
#include "downloads.h"
#include "keybindings.h"
#include "uri.h"

#include <assert.h>
#include <errno.h>
#include <glib/gi18n.h>   /* _() and other internationalization/localization helpers */
#include <libsoup/soup.h> /* soup* */
#include <locale.h>       /* LC_* */
#include <stdio.h>        /* perror(), fprintf(), snprintf() */
#include <stdlib.h>       /* malloc() */
#include <unistd.h>       /* access() */

const gchar *homepage = "https://hacktivis.me/projects/badwolf";
const gchar *version  = VERSION;

static gboolean filters_pending = TRUE;
static gchar *web_extensions_directory;
static uint64_t context_id_counter = 0;
GtkTreeModel *bookmarks_completion_model;
static GtkTreeModel *address_completion_model;

static gboolean WebViewCb_close(WebKitWebView *webView, gpointer user_data);
static gboolean WebViewCb_web_process_terminated(WebKitWebView *webView,
                                                 WebKitWebProcessTerminationReason reason,
                                                 gpointer user_data);
static gboolean
WebViewCb_notify__uri(WebKitWebView *webView, GParamSpec *pspec, gpointer user_data);
static gboolean
WebViewCb_notify__title(WebKitWebView *webView, GParamSpec *pspec, gpointer user_data);
static gboolean
WebViewCb_notify__is__playing__audio(WebKitWebView *webView, GParamSpec *pspec, gpointer user_data);
static gboolean WebViewCb_notify__estimated_load_progress(WebKitWebView *webView,
                                                          GParamSpec *pspec,
                                                          gpointer user_data);
static gboolean WebViewCb_mouse_target_changed(WebKitWebView *webView,
                                               WebKitHitTestResult *hit,
                                               guint modifiers,
                                               gpointer user_data);
static WebKitWebView *WebViewCb_create(WebKitWebView *related_web_view,
                                       WebKitNavigationAction *navigation_action,
                                       gpointer user_data);
static gboolean WebViewCb_permission_request(WebKitWebView *web_view,
                                             WebKitPermissionRequest *request,
                                             gpointer user_data);
static gboolean WebViewCb_decide_policy(WebKitWebView *web_view,
                                        WebKitPolicyDecision *decision,
                                        WebKitPolicyDecisionType decision_type,
                                        gpointer user_data);
static void
WebViewCb_load_changed(WebKitWebView *webView, WebKitLoadEvent load_event, gpointer user_data);
static void web_contextCb_download_started(WebKitWebContext *web_context,
                                           WebKitDownload *download,
                                           gpointer user_data);
static gboolean locationCb_activate(GtkEntry *location, gpointer user_data);
static void backCb_clicked(GtkButton *back, gpointer user_data);
static void forwardCb_clicked(GtkButton *forward, gpointer user_data);
static gboolean SearchEntryCb_next__match(GtkSearchEntry *search, gpointer user_data);
static gboolean SearchEntryCb_previous__match(GtkSearchEntry *search, gpointer user_data);
static gboolean SearchEntryCb_search__changed(GtkSearchEntry *search, gpointer user_data);
static gboolean SearchEntryCb_stop__search(GtkSearchEntry *search, gpointer user_data);
static void new_tabCb_clicked(GtkButton *new_tab, gpointer user_data);
static void closeCb_clicked(GtkButton *close, gpointer user_data);
static void
notebookCb_switch__page(GtkNotebook *notebook, GtkWidget *page, guint page_num, gpointer user_data);
static struct Client *
new_browser_deferred(struct Window *window, const gchar *target_url);
void content_managerCb_ready(GObject *store, GAsyncResult *result, gpointer user_data);

static gboolean
WebViewCb_close(WebKitWebView *webView, gpointer user_data)
{
	(void)webView;
	struct Client *browser = (struct Client *)user_data;

	struct Window *window = browser->window;
	gtk_widget_destroy(browser->box);
	if(gtk_notebook_get_n_pages(GTK_NOTEBOOK(window->notebook)) == 0)
		badwolf_new_tab(GTK_NOTEBOOK(window->notebook), new_browser(window, NULL, NULL), TRUE);

	free(browser);

	return TRUE;
}

static gboolean
WebViewCb_web_process_terminated(WebKitWebView *webView,
                                 WebKitWebProcessTerminationReason reason,
                                 gpointer user_data)
{
	(void)webView;
	struct Client *browser = (struct Client *)user_data;

	switch(reason)
	{
	case WEBKIT_WEB_PROCESS_CRASHED:
		fprintf(stderr, "%s", _("the web process crashed.\n"));
		webView_tab_label_change(browser, _("Crashed"));
		break;
	case WEBKIT_WEB_PROCESS_EXCEEDED_MEMORY_LIMIT:
		fprintf(stderr, "%s", _("the web process exceeded the memory limit.\n"));
		webView_tab_label_change(browser, _("Out of Memory"));
		break;
	default:
		fprintf(stderr, "%s", _("the web process terminated for an unknown reason.\n"));
		webView_tab_label_change(browser, _("Unknown Crash"));
	}

	return FALSE;
}

static gboolean
WebViewCb_notify__uri(WebKitWebView *webView, GParamSpec *pspec, gpointer user_data)
{
	(void)webView;
	(void)pspec;
	const gchar *location_uri;
	struct Client *browser = (struct Client *)user_data;

	location_uri = webkit_web_view_get_uri(browser->webView);

	gtk_entry_set_text(GTK_ENTRY(browser->location), location_uri);

	if(webkit_uri_for_display(location_uri) != location_uri)
		gtk_widget_set_tooltip_text(browser->location, webkit_uri_for_display(location_uri));
	else
		gtk_widget_set_has_tooltip(browser->location, false);

	return TRUE;
}

GtkWidget *
badwolf_new_tab_box(const gchar *title, struct Client *browser)
{
	GtkWidget *tab_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_widget_set_name(tab_box, "browser__tabbox");
	GtkWidget *close =
	    gtk_button_new_from_icon_name("window-close-symbolic", GTK_ICON_SIZE_LARGE_TOOLBAR);
	gtk_widget_set_name(close, "browser__tabbox__close");
	GtkWidget *label = gtk_label_new(title);
	gtk_widget_set_name(label, "browser__tabbox__label");
	GtkWidget *playing =
	    gtk_image_new_from_icon_name("audio-volume-high-symbolic", GTK_ICON_SIZE_SMALL_TOOLBAR);
	gtk_widget_set_name(playing, "browser__tabbox__playing");

#ifdef BADWOLF_TAB_BOX_WIDTH
	gtk_widget_set_size_request(label, BADWOLF_TAB_BOX_WIDTH, -1);
#endif
#ifdef BADWOLF_TAB_LABEL_CHARWIDTH
	gtk_label_set_width_chars(GTK_LABEL(label), BADWOLF_TAB_LABEL_CHARWIDTH);
#endif
	gtk_widget_set_hexpand(tab_box, BADWOLF_TAB_HEXPAND);

	gtk_label_set_ellipsize(GTK_LABEL(label), BADWOLF_TAB_LABEL_ELLIPSIZE);
	gtk_label_set_single_line_mode(GTK_LABEL(label), TRUE);

	gtk_box_pack_start(GTK_BOX(tab_box), playing, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(tab_box), label, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(tab_box), close, FALSE, FALSE, 0);

	gtk_button_set_relief(GTK_BUTTON(close), GTK_RELIEF_NONE);

	g_signal_connect(close, "clicked", G_CALLBACK(closeCb_clicked), browser);

	gtk_widget_set_tooltip_text(tab_box, title);

	gtk_widget_show_all(tab_box);
	gtk_widget_set_visible(playing, webkit_web_view_is_playing_audio(browser->webView));

	return tab_box;
}

static gboolean
WebViewCb_notify__title(WebKitWebView *webView, GParamSpec *pspec, gpointer user_data)
{
	(void)webView;
	(void)pspec;
	struct Client *browser = (struct Client *)user_data;

	webView_tab_label_change(browser, NULL);

	return TRUE;
}

static gboolean
WebViewCb_notify__is__playing__audio(WebKitWebView *webView, GParamSpec *pspec, gpointer user_data)
{
	(void)webView;
	(void)pspec;
	struct Client *browser = (struct Client *)user_data;

	webView_tab_label_change(browser, NULL);

	return TRUE;
}

void
webView_tab_label_change(struct Client *browser, const gchar *title)
{
	GtkWidget *notebook = browser->window->notebook;

#define title_IS_EMPTY (title == NULL) || strnlen(title, 2) == 0

	if(title_IS_EMPTY) title = webkit_web_view_get_title(browser->webView);
	if(title_IS_EMPTY) title = webkit_web_view_get_uri(browser->webView);
	if(title_IS_EMPTY) title = "BadWolf";

	gtk_notebook_set_tab_label(
	    GTK_NOTEBOOK(notebook), browser->box, badwolf_new_tab_box(title, browser));
	gtk_notebook_set_menu_label_text(GTK_NOTEBOOK(notebook), browser->box, title);

	// Set the window title if the title change was on the current tab
	if(gtk_notebook_page_num(GTK_NOTEBOOK(notebook), browser->box) ==
	   gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook)))
		gtk_window_set_title(GTK_WINDOW(browser->window->main_window), title);
}

static gboolean
WebViewCb_notify__estimated_load_progress(WebKitWebView *webView,
                                          GParamSpec *pspec,
                                          gpointer user_data)
{
	(void)webView;
	(void)pspec;
	struct Client *browser = (struct Client *)user_data;
	gdouble progress;

	progress = webkit_web_view_get_estimated_load_progress(browser->webView);

	if(progress >= 1) progress = 0;

	gtk_entry_set_progress_fraction(GTK_ENTRY(browser->location), progress);

	return TRUE;
}

static gboolean
WebViewCb_mouse_target_changed(WebKitWebView *webView,
                               WebKitHitTestResult *hit,
                               guint modifiers,
                               gpointer user_data)
{
	(void)webView;
	(void)modifiers;
	struct Client *browser = (struct Client *)user_data;

	if(webkit_hit_test_result_context_is_link(hit))
	{
		const gchar *link_uri = webkit_hit_test_result_get_link_uri(hit);

		gtk_label_set_text(GTK_LABEL(browser->statuslabel), webkit_uri_for_display(link_uri));
	}
	else
		gtk_label_set_text(GTK_LABEL(browser->statuslabel), NULL);

	return FALSE;
}

static gboolean
WebViewCb_scroll_event(GtkWidget *widget, GdkEvent *event, gpointer data)
{
	(void)widget;
	struct Client *browser = (struct Client *)data;
	gdouble delta_x, delta_y;
	gdouble zoom;

	if(((GdkEventScroll *)event)->state & GDK_CONTROL_MASK)
	{
		gdk_event_get_scroll_deltas(event, &delta_x, &delta_y);
		zoom = webkit_web_view_get_zoom_level(WEBKIT_WEB_VIEW(browser->webView));
		zoom -= delta_y * 0.1;
		webkit_web_view_set_zoom_level(WEBKIT_WEB_VIEW(browser->webView), zoom);
		return TRUE;
	}

	return FALSE;
}

static WebKitWebView *
WebViewCb_create(WebKitWebView *related_web_view,
                 WebKitNavigationAction *navigation_action,
                 gpointer user_data)
{
	(void)navigation_action;
	struct Client *old_browser = (struct Client *)user_data;
	struct Client *browser     = NULL;

	// shouldn't be needed but better be safe
	old_browser->webView = related_web_view;

	browser = new_browser(old_browser->window, NULL, old_browser);

	if(badwolf_new_tab(GTK_NOTEBOOK(old_browser->window->notebook), browser, TRUE) < 0)
		return NULL;
	else
		return browser->webView;
}

static gboolean
WebViewCb_permission_request(WebKitWebView *web_view,
                             WebKitPermissionRequest *request,
                             gpointer user_data)
{
	(void)web_view;
	(void)user_data;

	webkit_permission_request_deny(request);

	return TRUE; /* Stop other handlers */
}

static gboolean
WebViewCb_decide_policy(WebKitWebView *web_view,
                        WebKitPolicyDecision *decision,
                        WebKitPolicyDecisionType decision_type,
                        gpointer user_data)
{
	WebKitResponsePolicyDecision *r;
	(void)web_view;
	(void)user_data;

	switch(decision_type)
	{
	case WEBKIT_POLICY_DECISION_TYPE_RESPONSE:
		r = WEBKIT_RESPONSE_POLICY_DECISION(decision);
		if(!webkit_response_policy_decision_is_mime_type_supported(r))
			webkit_policy_decision_download(decision);
		else
			webkit_policy_decision_use(decision);
		break;
	default:
		/* Use whatever default there is. */
		return FALSE;
	}

	return TRUE;
}

static void
WebViewCb_load_changed(WebKitWebView *webView, WebKitLoadEvent load_event, gpointer user_data)
{
	if(load_event == WEBKIT_LOAD_STARTED)
		g_object_set_data(G_OBJECT(webView), "history-committed", NULL);
	else if(load_event == WEBKIT_LOAD_COMMITTED)
		g_object_set_data(G_OBJECT(webView), "history-committed", GINT_TO_POINTER(TRUE));
	else if(load_event == WEBKIT_LOAD_FINISHED &&
	        g_object_get_data(G_OBJECT(webView), "history-committed"))
	{
		g_object_set_data(G_OBJECT(webView), "history-committed", NULL);
		bookmarks_record_visit(webkit_web_view_get_uri(webView), webkit_web_view_get_title(webView));
	}
	struct Client *browser = (struct Client *)user_data;

	gtk_widget_set_sensitive(browser->back, webkit_web_view_can_go_back(browser->webView));
	gtk_widget_set_sensitive(browser->forward, webkit_web_view_can_go_forward(browser->webView));
}

static char *
detail_tls_certificate_flags(GTlsCertificateFlags tls_errors)
{
	GString *errors = g_string_new(NULL);

	g_string_append_printf(errors,
	                       _("Couldn't verify the TLS certificate to ensure a better security of the "
	                         "connection. You might want to verify your machine and network.\n\n"));

	if(tls_errors & G_TLS_CERTIFICATE_UNKNOWN_CA)
		g_string_append_printf(errors, _("Error: The X509 Certificate Authority is unknown.\n"));

	if(tls_errors & G_TLS_CERTIFICATE_BAD_IDENTITY)
		g_string_append(errors, _("Error: The given identity doesn't match the expected one.\n"));

	if(tls_errors & G_TLS_CERTIFICATE_NOT_ACTIVATED)
		g_string_append(errors,
		                _("Error: The certificate isn't valid yet. Check your system's clock.\n"));

	if(tls_errors & G_TLS_CERTIFICATE_EXPIRED)
		g_string_append(errors, _("Error: The certificate has expired. Check your system's clock.\n"));

	if(tls_errors & G_TLS_CERTIFICATE_REVOKED)
		g_string_append(errors, _("Error: The certificate has been revoked.\n"));

	if(tls_errors & G_TLS_CERTIFICATE_INSECURE)
		g_string_append(errors, _("Error: The certificate is considered to be insecure.\n"));

	if(tls_errors & G_TLS_CERTIFICATE_GENERIC_ERROR)
		g_string_append(errors, _("Error: Some unknown error occurred validating the certificate.\n"));

	return g_string_free(errors, FALSE);
}

static gboolean
WebViewCb_load_failed_with_tls_errors(WebKitWebView *web_view,
                                      gchar *failing_text,
                                      GTlsCertificate *certificate,
                                      GTlsCertificateFlags errors,
                                      gpointer user_data)
{
	(void)web_view;
	(void)certificate;
	(void)errors;
	struct Client *browser = (struct Client *)user_data;
	gchar *error_details   = detail_tls_certificate_flags(errors);
	gint dialog_response;
	GUri *failing_uri = g_uri_parse(failing_text, G_URI_FLAGS_NONE, NULL);

	GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(browser->window->main_window),
	                                           GTK_DIALOG_MODAL & GTK_DIALOG_DESTROY_WITH_PARENT,
	                                           GTK_MESSAGE_ERROR,
	                                           GTK_BUTTONS_NONE,
	                                           _("TLS Error for %s."),
	                                           failing_text);
	gtk_dialog_add_buttons(
	    GTK_DIALOG(dialog), _("Temporarily Add Exception"), 1, _("Continue"), 0, NULL);
	gtk_dialog_set_default_response(GTK_DIALOG(dialog), 0);
	gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s\n", error_details);

	dialog_response = gtk_dialog_run(GTK_DIALOG(dialog));

	if(dialog_response == 1 && failing_uri && g_uri_get_host(failing_uri))
	{
		webkit_web_context_allow_tls_certificate_for_host(
		    webkit_web_view_get_context(browser->webView), certificate, g_uri_get_host(failing_uri));
		webkit_web_view_reload(browser->webView);
	}

	g_clear_pointer(&failing_uri, g_uri_unref);
	g_free(error_details);
	gtk_widget_destroy(dialog);

	return FALSE; /* propagate the event further */
}

static void
web_contextCb_download_started(WebKitWebContext *web_context,
                               WebKitDownload *webkit_download,
                               gpointer user_data)
{
	(void)web_context;
	struct Window *window     = user_data;
	struct Download *download = malloc(sizeof(struct Download));

	assert(webkit_download);

	if(download != NULL)
	{
		download->window = window;

		download_new_entry(webkit_download, download);

		g_signal_connect(
		    G_OBJECT(webkit_download), "received-data", G_CALLBACK(downloadCb_received_data), download);
		g_signal_connect(G_OBJECT(webkit_download),
		                 "created-destination",
		                 G_CALLBACK(downloadCb_created_destination),
		                 download);
		g_signal_connect(G_OBJECT(webkit_download), "failed", G_CALLBACK(downloadCb_failed), download);
		g_signal_connect(
		    G_OBJECT(webkit_download), "finished", G_CALLBACK(downloadCb_finished), download);
	}

	g_signal_connect(G_OBJECT(webkit_download),
	                 "decide-destination",
	                 G_CALLBACK(downloadCb_decide_destination),
	                 user_data);
}

static gboolean
locationCb_activate(GtkEntry *location, gpointer user_data)
{
	struct Client *browser = (struct Client *)user_data;

	webkit_web_view_load_uri(browser->webView,
	                         badwolf_ensure_uri_scheme(gtk_entry_get_text(location), TRUE));

	return TRUE;
}

static gboolean
is_bookmarked_url(const gchar *url)
{
	if(!bookmarks_completion_model || !url) return FALSE;
	GtkTreeIter iter;
	for(gboolean valid = gtk_tree_model_get_iter_first(bookmarks_completion_model, &iter); valid;
	    valid = gtk_tree_model_iter_next(bookmarks_completion_model, &iter))
	{
		g_autofree gchar *bookmark_url = NULL;
		gtk_tree_model_get(bookmarks_completion_model, &iter, 0, &bookmark_url, -1);
		if(g_strcmp0(bookmark_url, url) == 0) return TRUE;
	}
	return FALSE;
}

static gboolean
locationCb_match_selected(GtkEntryCompletion *completion, GtkTreeModel *model,
                          GtkTreeIter *row, gpointer user_data)
{
	GtkEntry *entry = GTK_ENTRY(gtk_entry_completion_get_entry(completion));
	g_autofree gchar *url = NULL;
	gtk_tree_model_get(model, row, 0, &url, -1);
	if(!url) return FALSE;
	struct Client *browser = user_data;
	if(is_bookmarked_url(url))
	{
		badwolf_new_tab(
		    GTK_NOTEBOOK(browser->window->notebook), new_browser(browser->window, url, NULL), TRUE);
		return TRUE;
	}
	gtk_entry_set_text(entry, url);
	return locationCb_activate(entry, user_data);
}

static void
backCb_clicked(GtkButton *back, gpointer user_data)
{
	(void)back;
	struct Client *browser = (struct Client *)user_data;

	webkit_web_view_go_back(browser->webView);
}

static void
forwardCb_clicked(GtkButton *forward, gpointer user_data)
{
	(void)forward;
	struct Client *browser = (struct Client *)user_data;

	webkit_web_view_go_forward(browser->webView);
}

static gboolean
SearchEntryCb_next__match(GtkSearchEntry *search, gpointer user_data)
{
	(void)search;
	struct Client *browser               = (struct Client *)user_data;
	WebKitFindController *findController = webkit_web_view_get_find_controller(browser->webView);

	webkit_find_controller_search_next(findController);

	return TRUE;
}

static gboolean
SearchEntryCb_previous__match(GtkSearchEntry *search, gpointer user_data)
{
	(void)search;
	struct Client *browser               = (struct Client *)user_data;
	WebKitFindController *findController = webkit_web_view_get_find_controller(browser->webView);

	webkit_find_controller_search_previous(findController);

	return TRUE;
}

static gboolean
SearchEntryCb_search__changed(GtkSearchEntry *search, gpointer user_data)
{
	struct Client *browser               = (struct Client *)user_data;
	WebKitFindController *findController = webkit_web_view_get_find_controller(browser->webView);
	const gchar *search_text             = gtk_entry_get_text(GTK_ENTRY(search));

	webkit_find_controller_search(findController, search_text, 0, 0);

	return TRUE;
}

static gboolean
SearchEntryCb_stop__search(GtkSearchEntry *search, gpointer user_data)
{
	(void)search;
	struct Client *browser               = (struct Client *)user_data;
	WebKitFindController *findController = webkit_web_view_get_find_controller(browser->webView);

	webkit_find_controller_search_finish(findController);

	return TRUE;
}

static gboolean
widgetCb_drop_button3_event(GtkWidget *widget, GdkEvent *event, gpointer user_data)
{
	(void)widget;
	(void)user_data;

	// Button3 being right-click on right-handed mode, left-click on left-handed mode
	return ((GdkEventButton *)event)->button == 3;
}

static gchar *
session_preferences_path(void)
{
	return g_build_filename(g_get_user_config_dir(), "badwolf", "session.ini", NULL);
}

static GKeyFile *
load_session_preferences(void)
{
	g_autofree gchar *path = session_preferences_path();
	GKeyFile *preferences = g_key_file_new();
	g_autoptr(GError) error = NULL;
	if(!g_key_file_load_from_file(preferences, path, G_KEY_FILE_KEEP_COMMENTS, &error) &&
	   !g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT))
		g_warning("Could not read browsing session preferences: %s", error->message);
	return preferences;
}

static gboolean
save_session_preferences(GKeyFile *preferences, GError **error)
{
	g_autofree gchar *path = session_preferences_path();
	g_autofree gchar *directory = g_path_get_dirname(path);
	gsize length;
	g_autofree gchar *contents = g_key_file_to_data(preferences, &length, NULL);
	if(g_mkdir_with_parents(directory, 0700) < 0)
	{
		g_set_error_literal(error, G_FILE_ERROR, g_file_error_from_errno(errno), g_strerror(errno));
		return FALSE;
	}
	return g_file_set_contents_full(path, contents, (gssize)length, G_FILE_SET_CONTENTS_CONSISTENT, 0600, error);
}

static gboolean
load_stay_signed_in(void)
{
	g_autofree gchar *path = session_preferences_path();
	g_autoptr(GKeyFile) preferences = g_key_file_new();
	g_autoptr(GError) error = NULL;
	if(!g_key_file_load_from_file(preferences, path, G_KEY_FILE_NONE, &error))
	{
		if(g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT)) return TRUE;
		g_warning("Could not read browsing session preferences: %s", error->message);
		return FALSE;
	}
	gboolean enabled = g_key_file_get_boolean(preferences, "Browsing", "StaySignedIn", &error);
	if(error) g_warning("Could not read Stay Signed In: %s", error->message);
	return enabled;
}

static gboolean
load_restore_last_tabs(void)
{
	g_autoptr(GKeyFile) preferences = load_session_preferences();
	g_autoptr(GError) error = NULL;
	gboolean enabled = g_key_file_get_boolean(preferences, "Browsing", "RestoreLastTabs", &error);
	if(error) return TRUE;
	return enabled;
}

static void
load_pending_tab(GtkWidget *page)
{
	if(!page) return;
	const gchar *uri = g_object_get_data(G_OBJECT(page), "pending-uri");
	if(!uri) return;
	WebKitWebView *view = g_object_get_data(G_OBJECT(page), "web-view");
	if(view) webkit_web_view_load_uri(view, uri);
	g_object_set_data(G_OBJECT(page), "pending-uri", NULL);
}

static gboolean
save_session_tabs(struct Window *window)
{
	g_autoptr(GKeyFile) preferences = load_session_preferences();
	g_autoptr(GError) error = NULL;
	if(!window->restore_last_tabs_preference)
		g_key_file_remove_group(preferences, "Session", NULL);
	else
	{
		GtkNotebook *notebook = GTK_NOTEBOOK(window->notebook);
		gint pages            = gtk_notebook_get_n_pages(notebook);
		gchar **tabs          = g_new0(gchar *, (gsize)pages + 1);
		for(gint i = 0; i < pages; i++)
		{
			GtkWidget *page = gtk_notebook_get_nth_page(notebook, i);
			const gchar *pending = page ? g_object_get_data(G_OBJECT(page), "pending-uri") : NULL;
			WebKitWebView *view = page ? g_object_get_data(G_OBJECT(page), "web-view") : NULL;
			const gchar *uri = pending ? pending : (view ? webkit_web_view_get_uri(view) : NULL);
			tabs[i] = (gchar *)((uri && *uri) ? uri : "about:blank");
		}
		g_key_file_set_string_list(
		    preferences, "Session", "Tabs", (const gchar *const *)tabs, (gsize)pages);
		g_free(tabs);
		gint current = gtk_notebook_get_current_page(notebook);
		g_key_file_set_integer(preferences, "Session", "ActiveTab", current < 0 ? 0 : current);
	}
	if(!save_session_preferences(preferences, &error))
	{
		g_warning("Could not save browsing session: %s", error->message);
		return FALSE;
	}
	return TRUE;
}

static void
restore_session_tabs(struct Window *window)
{
	g_autoptr(GKeyFile) preferences = load_session_preferences();
	gsize n_tabs = 0;
	g_auto(GStrv) tabs = g_key_file_get_string_list(preferences, "Session", "Tabs", &n_tabs, NULL);
	GtkNotebook *notebook = GTK_NOTEBOOK(window->notebook);
	window->restoring_session = TRUE;
	for(gsize i = 0; tabs && i < n_tabs; i++)
	{
		if(!tabs[i] || !*tabs[i]) continue;
		struct Client *browser = new_browser_deferred(window, tabs[i]);
		if(badwolf_new_tab(notebook, browser, TRUE) < 0) continue;
		if(browser && g_strcmp0(tabs[i], "about:blank") != 0)
			webView_tab_label_change(browser, tabs[i]);
	}
	window->restoring_session = FALSE;
	if(gtk_notebook_get_n_pages(notebook) == 0)
	{
		gtk_button_clicked(GTK_BUTTON(window->new_tab));
		return;
	}
	g_autoptr(GError) error = NULL;
	gint active = g_key_file_get_integer(preferences, "Session", "ActiveTab", &error);
	if(error) active = 0;
	gint pages = gtk_notebook_get_n_pages(notebook);
	if(active < 0) active = 0;
	if(active >= pages) active = pages - 1;
	gtk_notebook_set_current_page(notebook, active);
	load_pending_tab(gtk_notebook_get_nth_page(notebook, active));
}

static WebKitWebContext *
create_browsing_context(struct Window *window, gboolean persistent)
{
	g_autoptr(WebKitWebsiteDataManager) manager = NULL;
	g_autofree gchar *cookie_path = NULL;
	if(persistent)
	{
		g_autofree gchar *data = g_build_filename(g_get_user_data_dir(), "badwolf", "webkit-profile", NULL);
		g_autofree gchar *cache = g_build_filename(g_get_user_cache_dir(), "badwolf", "webkit-profile", NULL);
		if(g_mkdir_with_parents(data, 0700) < 0 || g_mkdir_with_parents(cache, 0700) < 0)
		{
			g_warning("Could not create persistent WebKit profile: %s", g_strerror(errno));
			return NULL;
		}
		manager = webkit_website_data_manager_new("base-data-directory", data,
		                                         "base-cache-directory", cache, NULL);
		cookie_path = g_build_filename(data, "cookies.sqlite", NULL);
		webkit_cookie_manager_set_persistent_storage(webkit_website_data_manager_get_cookie_manager(manager),
		                                             cookie_path, WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE);
	}
	else manager = webkit_website_data_manager_new_ephemeral();

	webkit_website_data_manager_set_itp_enabled(manager, TRUE);
	WebKitWebContext *context = webkit_web_context_new_with_website_data_manager(manager);
	webkit_web_context_set_sandbox_enabled(context, TRUE);
	webkit_web_context_set_web_extensions_directory(context, web_extensions_directory);
	g_signal_connect(context, "download-started", G_CALLBACK(web_contextCb_download_started), window);

	const gchar *l10n = g_getenv("BADWOLF_L10N");
	if(l10n)
	{
		g_auto(GStrv) languages = g_strsplit(l10n, ":", -1);
		webkit_web_context_set_spell_checking_languages(context, (const gchar *const *)languages);
		webkit_web_context_set_spell_checking_enabled(context, TRUE);
	}
	return context;
}

static struct Client *
create_browser(struct Window *window, const gchar *target_url, struct Client *old_browser, gboolean lazy)
{
	struct Client *browser = malloc(sizeof(struct Client));
	target_url             = badwolf_ensure_uri_scheme(target_url, (old_browser == NULL));
	g_autoptr(WebKitWebContext) ephemeral_context = NULL;

	if(browser == NULL) return NULL;

	browser->window     = window;
	browser->context_id = old_browser == NULL ? context_id_counter++ : old_browser->context_id;
	browser->box        = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_widget_set_name(browser->box, "browser__box");
	if(old_browser == NULL && lazy)
		g_object_set_data_full(
		    G_OBJECT(browser->box), "pending-uri", g_strdup(target_url), g_free);

	browser->toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_widget_set_name(browser->toolbar, "browser__toolbar");

	browser->back =
	    gtk_button_new_from_icon_name("go-previous-symbolic", GTK_ICON_SIZE_LARGE_TOOLBAR);
	gtk_widget_set_name(browser->back, "browser__back");

	browser->forward = gtk_button_new_from_icon_name("go-next-symbolic", GTK_ICON_SIZE_SMALL_TOOLBAR);
	gtk_widget_set_name(browser->forward, "browser__forward");

	browser->location = gtk_entry_new();
	gtk_widget_set_name(browser->location, "browser__location");

	browser->statusbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_widget_set_name(browser->statusbar, "browser__statusbar");
	browser->search = gtk_search_entry_new();
	gtk_widget_set_name(browser->search, "browser__search");
	browser->statuslabel = gtk_label_new(NULL);
	gtk_widget_set_name(browser->statuslabel, "browser__statuslabel");

	if(old_browser == NULL && !window->persistent_context)
		ephemeral_context = create_browsing_context(window, FALSE);
	WebKitSettings *settings = webkit_settings_new_with_settings(BADWOLF_WEBKIT_SETTINGS);
	/* A related view inherits its parent’s WebKit context. */
	browser->webView = WEBKIT_WEB_VIEW(g_object_new(WEBKIT_TYPE_WEB_VIEW,
	    old_browser ? "related-view" : "web-context",
	    old_browser ? G_OBJECT(old_browser->webView) :
	                  G_OBJECT(window->persistent_context ? window->persistent_context : ephemeral_context),
	    "settings", settings, "user-content-manager", window->content_manager, NULL));
	gtk_widget_set_name(GTK_WIDGET(browser->webView), "browser__webView");
	autofill_attach(browser->webView);
	g_object_unref(settings);

	gtk_box_pack_start(
	    GTK_BOX(browser->toolbar), GTK_WIDGET(browser->back), FALSE, FALSE, BADWOLF_TOOLBAR_PADDING);
	gtk_box_pack_start(GTK_BOX(browser->toolbar),
	                   GTK_WIDGET(browser->forward),
	                   FALSE,
	                   FALSE,
	                   BADWOLF_TOOLBAR_PADDING);
	gtk_box_pack_start(GTK_BOX(browser->toolbar),
	                   GTK_WIDGET(browser->location),
	                   TRUE,
	                   TRUE,
	                   BADWOLF_TOOLBAR_PADDING);
	GtkWidget *bookmark = bookmark_button_new(bookmarks_completion_model, GTK_WIDGET(browser->webView));
	g_object_set_data(G_OBJECT(browser->box), "web-view", browser->webView);
	g_object_set_data(G_OBJECT(browser->box), "location", browser->location);
	g_object_set_data(G_OBJECT(browser->box), "bookmark-button", bookmark);
	gtk_box_pack_start(GTK_BOX(browser->toolbar), bookmark, FALSE, FALSE, BADWOLF_TOOLBAR_PADDING);
	GtkWidget *passwords = gtk_button_new_with_label("Passwords");
	g_signal_connect_object(passwords, "clicked", G_CALLBACK(login_clicked), browser->webView, 0);
	gtk_box_pack_start(GTK_BOX(browser->toolbar), passwords, FALSE, FALSE, BADWOLF_TOOLBAR_PADDING);

	gtk_container_set_focus_child(GTK_CONTAINER(browser->box), browser->toolbar);
	gtk_container_set_focus_child(GTK_CONTAINER(browser->toolbar), browser->location);

	gtk_box_pack_start(
	    GTK_BOX(browser->box), GTK_WIDGET(browser->toolbar), FALSE, FALSE, BADWOLF_BOX_PADDING);
	gtk_box_pack_start(
	    GTK_BOX(browser->box), GTK_WIDGET(browser->webView), TRUE, TRUE, BADWOLF_BOX_PADDING);

	gtk_box_pack_start(
	    GTK_BOX(browser->box), GTK_WIDGET(browser->statusbar), FALSE, FALSE, BADWOLF_BOX_PADDING);

	gtk_box_pack_start(GTK_BOX(browser->statusbar),
	                   GTK_WIDGET(browser->search),
	                   FALSE,
	                   FALSE,
	                   BADWOLF_STATUSBAR_PADDING);
	gtk_box_pack_start(GTK_BOX(browser->statusbar),
	                   GTK_WIDGET(browser->statuslabel),
	                   FALSE,
	                   FALSE,
	                   BADWOLF_STATUSBAR_PADDING);

	gtk_widget_set_halign(browser->statusbar, GTK_ALIGN_START);

	gtk_label_set_single_line_mode(GTK_LABEL(browser->statuslabel), TRUE);
	gtk_label_set_ellipsize(GTK_LABEL(browser->statuslabel), BADWOLF_STATUSLABEL_ELLIPSIZE);

	if(address_completion_model != NULL)
	{
		GtkEntryCompletion *location_completion = gtk_entry_completion_new();

		bookmarks_completion_setup(location_completion, address_completion_model);
		gtk_entry_set_completion(GTK_ENTRY(browser->location), location_completion);
		g_signal_connect(location_completion, "match-selected",
		                 G_CALLBACK(locationCb_match_selected), browser);
		g_object_unref(location_completion);
	}

	gtk_entry_set_text(GTK_ENTRY(browser->location), target_url);
	gtk_entry_set_input_purpose(GTK_ENTRY(browser->location), GTK_INPUT_PURPOSE_URL);

	gtk_entry_set_placeholder_text(GTK_ENTRY(browser->search), _("search in current page"));

	/* signals for back/forward buttons */
	g_signal_connect(browser->back, "clicked", G_CALLBACK(backCb_clicked), browser);
	g_signal_connect(browser->forward, "clicked", G_CALLBACK(forwardCb_clicked), browser);
	/* prevents GtkNotebook from spawning it's context-menu */
	g_signal_connect(
	    browser->back, "button-press-event", G_CALLBACK(widgetCb_drop_button3_event), NULL);
	g_signal_connect(
	    browser->back, "button-release-event", G_CALLBACK(widgetCb_drop_button3_event), NULL);
	g_signal_connect(
	    browser->forward, "button-press-event", G_CALLBACK(widgetCb_drop_button3_event), NULL);
	g_signal_connect(
	    browser->forward, "button-release-event", G_CALLBACK(widgetCb_drop_button3_event), NULL);

	/* signals for location entry widget */
	g_signal_connect(browser->location, "activate", G_CALLBACK(locationCb_activate), browser);

	/* signals for WebView widget */
	/* Suppress WebKit’s default dialog for page-initiated print requests. */
	g_signal_connect(browser->webView, "print", G_CALLBACK(gtk_true), NULL);
	g_signal_connect(browser->webView,
	                 "web-process-terminated",
	                 G_CALLBACK(WebViewCb_web_process_terminated),
	                 browser);
	g_signal_connect(browser->webView, "notify::uri", G_CALLBACK(WebViewCb_notify__uri), browser);
	g_signal_connect(browser->webView, "notify::title", G_CALLBACK(WebViewCb_notify__title), browser);
	g_signal_connect(browser->webView,
	                 "notify::is-playing-audio",
	                 G_CALLBACK(WebViewCb_notify__is__playing__audio),
	                 browser);
	g_signal_connect(browser->webView,
	                 "mouse-target-changed",
	                 G_CALLBACK(WebViewCb_mouse_target_changed),
	                 browser);
	g_signal_connect(browser->webView,
	                 "notify::estimated-load-progress",
	                 G_CALLBACK(WebViewCb_notify__estimated_load_progress),
	                 browser);
	g_signal_connect(browser->webView, "create", G_CALLBACK(WebViewCb_create), browser);
	g_signal_connect(browser->webView, "close", G_CALLBACK(WebViewCb_close), browser);
	g_signal_connect(
	    browser->webView, "key-press-event", G_CALLBACK(WebViewCb_key_press_event), browser);
	g_signal_connect(browser->webView, "scroll-event", G_CALLBACK(WebViewCb_scroll_event), browser);
	g_signal_connect(
	    browser->webView, "permission-request", G_CALLBACK(WebViewCb_permission_request), NULL);
	g_signal_connect(browser->webView, "decide-policy", G_CALLBACK(WebViewCb_decide_policy), NULL);
	g_signal_connect(browser->webView,
	                 "load-failed-with-tls-errors",
	                 G_CALLBACK(WebViewCb_load_failed_with_tls_errors),
	                 browser);
	g_signal_connect(browser->webView, "load-changed", G_CALLBACK(WebViewCb_load_changed), browser);

	/* signals for search widget */
	g_signal_connect(browser->search, "next-match", G_CALLBACK(SearchEntryCb_next__match), browser);
	g_signal_connect(
	    browser->search, "previous-match", G_CALLBACK(SearchEntryCb_previous__match), browser);
	g_signal_connect(
	    browser->search, "search-changed", G_CALLBACK(SearchEntryCb_search__changed), browser);
	g_signal_connect(browser->search, "stop-search", G_CALLBACK(SearchEntryCb_stop__search), browser);

	/* signals for box container */
	g_signal_connect(browser->box, "key-press-event", G_CALLBACK(boxCb_key_press_event), browser);

	if(old_browser == NULL && !lazy) webkit_web_view_load_uri(browser->webView, target_url);

	return browser;
}

struct Client *
new_browser(struct Window *window, const gchar *target_url, struct Client *old_browser)
{
	return create_browser(window, target_url, old_browser, FALSE);
}

static struct Client *
new_browser_deferred(struct Window *window, const gchar *target_url)
{
	return create_browser(window, target_url, NULL, TRUE);
}

/* badwolf_new_tab: Inserts struct Client *browser in GtkNotebook *notebook 
 * and optionally switches selected tab to it.
 *
 * returns:
 * 0  : Ran successfully
 * -1 : Failed to insert a page for browser->box
 * -2 : browser is NULL
 */
int
badwolf_new_tab(GtkNotebook *notebook, struct Client *browser, bool auto_switch)
{
	gint current_page = gtk_notebook_get_current_page(notebook);
	gchar *title      = _("New tab");

	if(browser == NULL) return -2;

	gtk_widget_show_all(browser->box);

	if(gtk_notebook_insert_page(notebook, browser->box, badwolf_new_tab_box(title, browser),
	                            current_page + 1) == -1) return -1;

	gtk_notebook_set_tab_reorderable(notebook, browser->box, TRUE);
	gtk_notebook_set_menu_label_text(GTK_NOTEBOOK(notebook), browser->box, title);

	gtk_widget_queue_draw(GTK_WIDGET(notebook));

	if(auto_switch)
	{
		gtk_notebook_set_current_page(notebook, gtk_notebook_page_num(notebook, browser->box));
		gtk_widget_grab_focus(GTK_WIDGET(browser->webView));
	}

	return 0;
}

static void
focus_current_location(GtkNotebook *notebook)
{
	GtkWidget *page = gtk_notebook_get_nth_page(notebook, gtk_notebook_get_current_page(notebook));
	if(!page) return;

	GtkWidget *location = g_object_get_data(G_OBJECT(page), "location");
	gtk_widget_grab_focus(location);
	gtk_editable_select_region(GTK_EDITABLE(location), 0, -1);
}

static void
new_tabCb_clicked(GtkButton *new_tab, gpointer user_data)
{
	(void)new_tab;
	struct Window *window  = (struct Window *)user_data;
	struct Client *browser = new_browser(window, NULL, NULL);

	if(badwolf_new_tab(GTK_NOTEBOOK(window->notebook), browser, TRUE) == 0)
		focus_current_location(GTK_NOTEBOOK(window->notebook));
}

static GtkWidget *
add_menu(GtkWidget *bar, const gchar *name)
{
	GtkWidget *item = gtk_menu_item_new_with_mnemonic(name);
	GtkWidget *menu = gtk_menu_new();
	gtk_menu_item_set_submenu(GTK_MENU_ITEM(item), menu);
	gtk_menu_shell_append(GTK_MENU_SHELL(bar), item);
	return menu;
}

static void
open_bookmark(GtkWidget *item, gpointer data)
{
	struct Window *window = data;
	const gchar *uri = g_object_get_data(G_OBJECT(item), "uri");
	badwolf_new_tab(GTK_NOTEBOOK(window->notebook), new_browser(window, uri, NULL), TRUE);
}

static void
populate_bookmarks(GtkWidget *menu, gpointer data)
{
	/* Use the completion model so saves appear on the next menu opening. */
	GList *items = gtk_container_get_children(GTK_CONTAINER(menu));
	for(GList *item = items; item; item = item->next)
		gtk_widget_destroy(item->data);
	g_list_free(items);

	GtkTreeIter iter;
	GtkTreeModel *model = bookmarks_completion_model;
	if(!gtk_tree_model_get_iter_first(model, &iter))
	{
		GtkWidget *empty = gtk_menu_item_new_with_label(_("No bookmarks yet"));
		gtk_widget_set_sensitive(empty, FALSE);
		gtk_menu_shell_append(GTK_MENU_SHELL(menu), empty);
		gtk_widget_show(empty);
		return;
	}
	do
	{
		gchar *uri = NULL;
		g_autofree gchar *title = NULL;
		gtk_tree_model_get(model, &iter, 0, &uri, 1, &title, -1);
		GtkWidget *item = gtk_menu_item_new_with_label(title && *title ? title : uri);
		GtkLabel *label = GTK_LABEL(gtk_bin_get_child(GTK_BIN(item)));
		gtk_label_set_max_width_chars(label, 60);
		gtk_label_set_ellipsize(label, PANGO_ELLIPSIZE_END);
		gtk_widget_set_tooltip_text(item, uri);
		g_object_set_data_full(G_OBJECT(item), "uri", uri, g_free);
		g_signal_connect(item, "activate", G_CALLBACK(open_bookmark), data);
		gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
		gtk_widget_show_all(item);
	} while(gtk_tree_model_iter_next(model, &iter));
}

struct BookmarkBar
{
	struct Window *window;
	GtkWidget *bar;
	GtkWidget *buttons;
	GtkWidget *overflow;
	GtkWidget *popover;
	GtkWidget *search;
	GtkTreeView *list;
	GtkTreeModelFilter *filter;
	gchar *query;
	int width;
	int visible;
};

#define BOOKMARK_BUTTON_WIDTH 140

static gboolean
bookmark_matches(GtkTreeModel *model, GtkTreeIter *row, gpointer data)
{
	struct BookmarkBar *bar = data;
	if(!bar->query || !*bar->query)
	{
		int total = gtk_tree_model_iter_n_children(model, NULL);
		if(bar->visible >= total) return TRUE;
		GtkTreePath *path = gtk_tree_model_get_path(model, row);
		gboolean overflow = gtk_tree_path_get_indices(path)[0] >= bar->visible;
		gtk_tree_path_free(path);
		return overflow;
	}

	g_autofree gchar *url = NULL;
	g_autofree gchar *title = NULL;
	gtk_tree_model_get(model, row, 0, &url, 1, &title, -1);
	g_autofree gchar *folded_url = g_utf8_casefold(url ? url : "", -1);
	g_autofree gchar *folded_title = g_utf8_casefold(title ? title : "", -1);
	return strstr(folded_title, bar->query) || strstr(folded_url, bar->query);
}

static void
delete_bookmark(GtkMenuItem *item, gpointer data)
{
	(void)item;
	struct BookmarkBar *bar = data;
	const gchar *uri = g_object_get_data(G_OBJECT(item), "uri");
	g_autoptr(GError) error = NULL;
	if(bookmarks_remove(bookmarks_completion_model, uri, &error)) return;
	GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(bar->window->main_window),
	    GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
	    "%s", error->message);
	gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CLOSE);
	gtk_dialog_run(GTK_DIALOG(dialog));
	gtk_widget_destroy(dialog);
}

static void
show_bookmark_context_menu(struct BookmarkBar *bar, const gchar *uri, GdkEvent *event)
{
	GtkWidget *menu = gtk_menu_new();
	GtkWidget *delete = gtk_menu_item_new_with_label(_("Delete"));
	g_object_set_data_full(G_OBJECT(delete), "uri", g_strdup(uri), g_free);
	g_signal_connect(delete, "activate", G_CALLBACK(delete_bookmark), bar);
	gtk_menu_shell_append(GTK_MENU_SHELL(menu), delete);
	/* GTK emits deactivate before activate, so destroy only after selection-done. */
	g_signal_connect(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), NULL);
	gtk_widget_show_all(menu);
	gtk_menu_popup_at_pointer(GTK_MENU(menu), event);
}

static gboolean
bookmark_button_button_press(GtkWidget *widget, GdkEventButton *event, gpointer data)
{
	if(event->type != GDK_BUTTON_PRESS || event->button != 3) return FALSE;
	const gchar *uri = g_object_get_data(G_OBJECT(widget), "uri");
	if(!uri) return FALSE;
	show_bookmark_context_menu(data, uri, (GdkEvent *)event);
	return TRUE;
}

static gboolean
bookmark_list_button_press(GtkWidget *widget, GdkEventButton *event, gpointer data)
{
	struct BookmarkBar *bar = data;
	if(event->type != GDK_BUTTON_PRESS || event->button != 3) return FALSE;
	GtkTreePath *path = NULL;
	if(!gtk_tree_view_get_path_at_pos(
	       GTK_TREE_VIEW(widget), (gint)event->x, (gint)event->y, &path, NULL, NULL, NULL))
		return FALSE;
	GtkTreeModel *model = GTK_TREE_MODEL(bar->filter);
	GtkTreeIter row;
	if(gtk_tree_model_get_iter(model, &row, path))
	{
		g_autofree gchar *uri = NULL;
		gtk_tree_model_get(model, &row, 0, &uri, -1);
		if(uri) show_bookmark_context_menu(bar, uri, (GdkEvent *)event);
	}
	gtk_tree_path_free(path);
	return TRUE;
}

static void
populate_bookmark_toolbar(struct BookmarkBar *bar)
{
	GList *items = gtk_container_get_children(GTK_CONTAINER(bar->buttons));
	g_list_free_full(items, (GDestroyNotify)gtk_widget_destroy);
	GtkTreeModel *model = bookmarks_completion_model;
	int total = gtk_tree_model_iter_n_children(model, NULL);
	bar->visible = MIN(total, MAX(0, bar->width / BOOKMARK_BUTTON_WIDTH));
	gtk_widget_set_visible(bar->bar, total > 0);
	gtk_widget_set_tooltip_text(bar->overflow,
	    bar->visible < total ? _("More bookmarks") : _("Browse bookmarks"));

	GtkTreeIter row;
	for(int i = 0; i < bar->visible; i++)
	{
		gtk_tree_model_iter_nth_child(model, &row, NULL, i);
		gchar *uri = NULL;
		g_autofree gchar *title = NULL;
		gtk_tree_model_get(model, &row, 0, &uri, 1, &title, -1);
		GtkWidget *button = gtk_button_new();
		GtkWidget *label = gtk_label_new(title && *title ? title : uri);
		gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
		gtk_label_set_xalign(GTK_LABEL(label), 0);
		gtk_widget_set_size_request(button, BOOKMARK_BUTTON_WIDTH, -1);
		gtk_button_set_relief(GTK_BUTTON(button), GTK_RELIEF_NONE);
		gtk_container_add(GTK_CONTAINER(button), label);
		gtk_widget_set_tooltip_text(button, uri);
		g_object_set_data_full(G_OBJECT(button), "uri", uri, g_free);
		g_signal_connect(button, "clicked", G_CALLBACK(open_bookmark), bar->window);
		g_signal_connect(button, "button-press-event", G_CALLBACK(bookmark_button_button_press), bar);
		gtk_box_pack_start(GTK_BOX(bar->buttons), button, FALSE, FALSE, 0);
		gtk_widget_show_all(button);
	}
	gtk_tree_model_filter_refilter(bar->filter);
}

static void
bookmark_bar_resize(GtkWidget *widget, GtkAllocation *allocation, gpointer data)
{
	(void)widget;
	struct BookmarkBar *bar = data;
	int old_slots = bar->width / BOOKMARK_BUTTON_WIDTH;
	bar->width = allocation->width;
	if(old_slots != bar->width / BOOKMARK_BUTTON_WIDTH) populate_bookmark_toolbar(bar);
}

static void
bookmark_toolbar_changed(GtkWidget *widget)
{
	populate_bookmark_toolbar(g_object_get_data(G_OBJECT(widget), "bookmark-bar"));
}

static void
search_bookmarks(GtkEntry *entry, gpointer data)
{
	struct BookmarkBar *bar = data;
	g_free(bar->query);
	bar->query = g_utf8_casefold(gtk_entry_get_text(entry), -1);
	gtk_tree_model_filter_refilter(bar->filter);
}

static void
open_bookmark_row(struct BookmarkBar *bar, GtkTreePath *path)
{
	GtkTreeIter row;
	GtkTreeModel *model = GTK_TREE_MODEL(bar->filter);
	if(!gtk_tree_model_get_iter(model, &row, path)) return;
	g_autofree gchar *url = NULL;
	gtk_tree_model_get(model, &row, 0, &url, -1);
	gtk_popover_popdown(GTK_POPOVER(bar->popover));
	badwolf_new_tab(GTK_NOTEBOOK(bar->window->notebook), new_browser(bar->window, url, NULL), TRUE);
}

static void
activate_bookmark_row(GtkTreeView *view, GtkTreePath *path, GtkTreeViewColumn *column, gpointer data)
{
	(void)view;
	(void)column;
	open_bookmark_row(data, path);
}

static void
activate_bookmark_search(GtkEntry *entry, gpointer data)
{
	(void)entry;
	struct BookmarkBar *bar = data;
	GtkTreeSelection *selection = gtk_tree_view_get_selection(bar->list);
	GtkTreeModel *model = GTK_TREE_MODEL(bar->filter);
	GtkTreeIter row;
	if(!gtk_tree_selection_get_selected(selection, NULL, &row) &&
	   !gtk_tree_model_get_iter_first(model, &row)) return;
	GtkTreePath *path = gtk_tree_model_get_path(model, &row);
	open_bookmark_row(bar, path);
	gtk_tree_path_free(path);
}

static void
show_bookmark_overflow(GtkMenuButton *button, gpointer data)
{
	struct BookmarkBar *bar = data;
	if(!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(button))) return;
	gtk_entry_set_text(GTK_ENTRY(bar->search), "");
	gtk_tree_selection_unselect_all(gtk_tree_view_get_selection(bar->list));
	GtkAdjustment *scroll = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(bar->list));
	gtk_adjustment_set_value(scroll, gtk_adjustment_get_lower(scroll));
	gtk_widget_grab_focus(bar->search);
}

static void
bookmark_bar_free(gpointer data)
{
	struct BookmarkBar *bar = data;
	g_free(bar->query);
	g_free(bar);
}

static void
bookmark_popup_label(GtkTreeViewColumn *column, GtkCellRenderer *renderer,
                     GtkTreeModel *model, GtkTreeIter *row, gpointer data)
{
	(void)column;
	(void)data;
	g_autofree gchar *url = NULL;
	g_autofree gchar *title = NULL;
	gtk_tree_model_get(model, row, 0, &url, 1, &title, -1);
	const gchar *label = title && *title ? title : (url ? url : "");
	g_autofree gchar *escaped_label = g_markup_escape_text(label, -1);
	g_autofree gchar *markup = NULL;
	if(title && *title && url && strcmp(title, url) != 0)
	{
		g_autofree gchar *escaped_url = g_markup_escape_text(url, -1);
		markup = g_strdup_printf(
		    "%s\n<span size=\"smaller\" foreground=\"#9a9a9a\">%s</span>", escaped_label, escaped_url);
	}
	else
		markup = g_strdup(escaped_label);
	g_object_set(renderer, "markup", markup, NULL);
}

static GtkWidget *
bookmark_toolbar(struct Window *window)
{
	struct BookmarkBar *bar = g_new0(struct BookmarkBar, 1);
	bar->window = window;
	bar->bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
	gtk_widget_set_name(bar->bar, "browser__bookmarks_toolbar");
	gtk_widget_set_no_show_all(bar->bar, TRUE);
	g_object_set_data_full(G_OBJECT(bar->bar), "bookmark-bar", bar, bookmark_bar_free);

	GtkWidget *viewport = gtk_scrolled_window_new(NULL, NULL);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(viewport), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
	bar->buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_container_add(GTK_CONTAINER(viewport), bar->buttons);
	gtk_box_pack_start(GTK_BOX(bar->bar), viewport, TRUE, TRUE, 0);
	bar->overflow = gtk_menu_button_new();
	gtk_button_set_image(GTK_BUTTON(bar->overflow),
	    gtk_image_new_from_icon_name("view-more-symbolic", GTK_ICON_SIZE_BUTTON));
	gtk_box_pack_end(GTK_BOX(bar->bar), bar->overflow, FALSE, FALSE, 0);
	bar->popover = gtk_popover_new(bar->overflow);
	gtk_popover_set_position(GTK_POPOVER(bar->popover), GTK_POS_BOTTOM);
	/* Let GTK stretch the popover across the full browser window width. */
	gtk_widget_set_hexpand(bar->popover, TRUE);
	gtk_menu_button_set_popover(GTK_MENU_BUTTON(bar->overflow), bar->popover);

	GtkWidget *panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
	gtk_container_set_border_width(GTK_CONTAINER(panel), 8);
	gtk_container_add(GTK_CONTAINER(bar->popover), panel);
	bar->search = gtk_search_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(bar->search), _("Search bookmarks"));
	gtk_box_pack_start(GTK_BOX(panel), bar->search, FALSE, FALSE, 0);
	GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(scroll), 420);
	gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(scroll), 320);
	gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 640);
	gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
	gtk_box_pack_start(GTK_BOX(panel), scroll, TRUE, TRUE, 0);

	bar->filter = GTK_TREE_MODEL_FILTER(gtk_tree_model_filter_new(bookmarks_completion_model, NULL));
	gtk_tree_model_filter_set_visible_func(bar->filter, bookmark_matches, bar, NULL);
	bar->list = GTK_TREE_VIEW(gtk_tree_view_new_with_model(GTK_TREE_MODEL(bar->filter)));
	g_object_unref(bar->filter);
	gtk_tree_view_set_headers_visible(bar->list, FALSE);
	gtk_tree_view_set_tooltip_column(bar->list, 0);
	gtk_tree_view_set_activate_on_single_click(bar->list, TRUE);
	GtkCellRenderer *text = gtk_cell_renderer_text_new();
	g_object_set(
	    text, "ellipsize", PANGO_ELLIPSIZE_END, "max-width-chars", 80, "ypad", 4, NULL);
	GtkTreeViewColumn *column = gtk_tree_view_column_new();
	gtk_tree_view_column_pack_start(column, text, TRUE);
	gtk_tree_view_column_set_expand(column, TRUE);
	gtk_tree_view_column_set_cell_data_func(column, text, bookmark_popup_label, NULL, NULL);
	gtk_tree_view_append_column(bar->list, column);
	gtk_container_add(GTK_CONTAINER(scroll), GTK_WIDGET(bar->list));

	g_signal_connect(viewport, "size-allocate", G_CALLBACK(bookmark_bar_resize), bar);
	g_signal_connect(bar->overflow, "toggled", G_CALLBACK(show_bookmark_overflow), bar);
	g_signal_connect(bar->search, "changed", G_CALLBACK(search_bookmarks), bar);
	g_signal_connect(bar->search, "activate", G_CALLBACK(activate_bookmark_search), bar);
	g_signal_connect(bar->list, "row-activated", G_CALLBACK(activate_bookmark_row), bar);
	g_signal_connect(bar->list, "button-press-event", G_CALLBACK(bookmark_list_button_press), bar);
	g_signal_connect_object(bookmarks_completion_model, "row-inserted",
	                        G_CALLBACK(bookmark_toolbar_changed), bar->bar, G_CONNECT_SWAPPED);
	g_signal_connect_object(bookmarks_completion_model, "row-changed",
	                        G_CALLBACK(bookmark_toolbar_changed), bar->bar, G_CONNECT_SWAPPED);
	g_signal_connect_object(bookmarks_completion_model, "row-deleted",
	                        G_CALLBACK(bookmark_toolbar_changed), bar->bar, G_CONNECT_SWAPPED);
	gtk_widget_show_all(panel);
	gtk_widget_show_all(viewport);
	gtk_widget_show_all(bar->overflow);
	populate_bookmark_toolbar(bar);
	return bar->bar;
}

static void
edit_bookmarks(GtkMenuItem *item, gpointer data)
{
	(void)item;
	struct Window *window = data;
	bookmarks_edit(GTK_WINDOW(window->main_window), bookmarks_completion_model);
}

static void
import_browser(GtkMenuItem *item, gpointer data)
{
	(void)item;
	struct Window *window = data;
	bookmarks_import_browser(GTK_WINDOW(window->main_window), bookmarks_completion_model);
}

static void
show_history(GtkMenuItem *item, gpointer data)
{
	(void)item;
	struct Window *window = data;
	g_autofree gchar *uri = bookmarks_show_history(GTK_WINDOW(window->main_window));
	if(uri)
		badwolf_new_tab(GTK_NOTEBOOK(window->notebook), new_browser(window, uri, NULL), TRUE);
}

static void
toggle_stay_signed_in(GtkCheckMenuItem *item, gpointer data)
{
	struct Window *window = data;
	gboolean enabled = gtk_check_menu_item_get_active(item);
	if(enabled == window->stay_signed_in_preference) return;
	g_autoptr(GKeyFile) preferences = load_session_preferences();
	g_key_file_set_boolean(preferences, "Browsing", "StaySignedIn", enabled);
	g_autoptr(GError) error = NULL;
	if(!save_session_preferences(preferences, &error))
		gtk_check_menu_item_set_active(item, window->stay_signed_in_preference);
	else
		window->stay_signed_in_preference = enabled;
	GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(window->main_window),
	    GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
	    error ? GTK_MESSAGE_ERROR : GTK_MESSAGE_INFO, GTK_BUTTONS_CLOSE, "%s",
	    error ? error->message : _("Restart Dark Badwolf to apply Stay Signed In."));
	gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CLOSE);
	gtk_dialog_run(GTK_DIALOG(dialog));
	gtk_widget_destroy(dialog);
}

static void
toggle_restore_last_tabs(GtkCheckMenuItem *item, gpointer data)
{
	struct Window *window = data;
	gboolean enabled = gtk_check_menu_item_get_active(item);
	if(enabled == window->restore_last_tabs_preference) return;
	g_autoptr(GKeyFile) preferences = load_session_preferences();
	g_key_file_set_boolean(preferences, "Browsing", "RestoreLastTabs", enabled);
	g_autoptr(GError) error = NULL;
	if(!save_session_preferences(preferences, &error))
		gtk_check_menu_item_set_active(item, window->restore_last_tabs_preference);
	else
		window->restore_last_tabs_preference = enabled;
	GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(window->main_window),
	    GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
	    error ? GTK_MESSAGE_ERROR : GTK_MESSAGE_INFO, GTK_BUTTONS_CLOSE, "%s",
	    error ? error->message : _("Restart Dark Badwolf to apply Restore Last Tabs."));
	gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CLOSE);
	gtk_dialog_run(GTK_DIALOG(dialog));
	gtk_widget_destroy(dialog);
}

static GtkWidget *
browser_menu(struct Window *window)
{
	GtkWidget *bar = gtk_menu_bar_new();
	GtkWidget *file = add_menu(bar, _("_File"));
	GtkWidget *edit = add_menu(bar, _("_Edit"));
	GtkWidget *edit_item = gtk_menu_item_new_with_mnemonic(_("_Edit Bookmarks"));
	gtk_menu_shell_append(GTK_MENU_SHELL(edit), edit_item);
	g_signal_connect(edit_item, "activate", G_CALLBACK(edit_bookmarks), window);
	GtkWidget *stay_signed_in = gtk_check_menu_item_new_with_mnemonic(_("Stay Signed _In"));
	gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(stay_signed_in), window->stay_signed_in_preference);
	gtk_widget_set_tooltip_text(stay_signed_in, _("Keep cookies and website data between launches. Changes apply after restart."));
	gtk_menu_shell_append(GTK_MENU_SHELL(edit), stay_signed_in);
	g_signal_connect(stay_signed_in, "toggled", G_CALLBACK(toggle_stay_signed_in), window);
	GtkWidget *restore_last_tabs =
	    gtk_check_menu_item_new_with_mnemonic(_("_Restore Last Tabs"));
	gtk_check_menu_item_set_active(
	    GTK_CHECK_MENU_ITEM(restore_last_tabs), window->restore_last_tabs_preference);
	gtk_widget_set_tooltip_text(restore_last_tabs,
	    _("Reopen the tabs from the last session on startup. Changes apply after restart."));
	gtk_menu_shell_append(GTK_MENU_SHELL(edit), restore_last_tabs);
	g_signal_connect(
	    restore_last_tabs, "toggled", G_CALLBACK(toggle_restore_last_tabs), window);
	GtkWidget *view = add_menu(bar, _("_View"));
	GtkWidget *bookmarks = add_menu(view, _("_Bookmarks"));
	window->downloads_menu = add_menu(view, _("_Downloads"));
	badwolf_downloads_init(window);
	GtkWidget *help = add_menu(bar, _("_Help"));
	GtkWidget *new_item = gtk_menu_item_new_with_mnemonic(_("_New Tab"));
	GtkWidget *import = gtk_menu_item_new_with_mnemonic(_("_Import from Browser…"));
	GtkWidget *history = gtk_menu_item_new_with_mnemonic(_("_History"));
	GtkWidget *exit_item = gtk_menu_item_new_with_mnemonic(_("E_xit"));
	GtkWidget *about = gtk_menu_item_new_with_mnemonic(_("_About"));

	gtk_menu_shell_append(GTK_MENU_SHELL(file), new_item);
	gtk_menu_shell_append(GTK_MENU_SHELL(file), import);
	gtk_menu_shell_append(GTK_MENU_SHELL(view), history);
	g_signal_connect(import, "activate", G_CALLBACK(import_browser), window);
	g_signal_connect(history, "activate", G_CALLBACK(show_history), window);
	gtk_menu_shell_append(GTK_MENU_SHELL(file), gtk_separator_menu_item_new());
	gtk_menu_shell_append(GTK_MENU_SHELL(file), exit_item);
	gtk_menu_shell_append(GTK_MENU_SHELL(help), about);
	g_signal_connect_swapped(new_item, "activate", G_CALLBACK(gtk_button_clicked), window->new_tab);
	g_signal_connect_swapped(exit_item, "activate", G_CALLBACK(gtk_window_close), window->main_window);
	g_signal_connect(bookmarks, "show", G_CALLBACK(populate_bookmarks), window);
	g_signal_connect_swapped(about, "activate", G_CALLBACK(badwolf_about_dialog), window);
	return bar;
}

static void
closeCb_clicked(GtkButton *close, gpointer user_data)
{
	(void)close;
	struct Client *browser = (struct Client *)user_data;

	webkit_web_view_try_close(browser->webView);
}

static void
notebookCb_switch__page(GtkNotebook *notebook, GtkWidget *page, guint page_num, gpointer user_data)
{
	(void)page_num;
	struct Window *window = (struct Window *)user_data;
	if(!window->restoring_session) load_pending_tab(page);
	GtkWidget *label      = gtk_notebook_get_tab_label(notebook, page);

	// TODO: Maybe find a better way to store the title
	if(label)
	{
		g_autofree gchar *title = gtk_widget_get_tooltip_text(label);
		gtk_window_set_title(GTK_WINDOW(window->main_window), title);
	}
}

static gboolean
main_windowCb_delete_event(GtkWidget *widget, GdkEvent *event, gpointer user_data)
{
	(void)widget;
	(void)event;
	save_session_tabs((struct Window *)user_data);
	return FALSE;
}

void
content_managerCb_ready(GObject *store, GAsyncResult *result, gpointer user_data)
{
	(void)store;
	struct Window *window = (struct Window *)user_data;
	GError *err           = NULL;

	WebKitUserContentFilter *filter =
	    webkit_user_content_filter_store_load_finish(window->content_store, result, &err);
	filters_pending = FALSE;

	if(filter == NULL)
	{
		if(err == NULL)
		{
			fprintf(stderr, _("badwolf: failed to load content-filter, err: [%d] %s\n"), -1, "unknown");
		}
		else
		{
			fprintf(stderr,
			        _("badwolf: failed to load content-filter, err: [%d] %s\n"),
			        err->code,
			        err->message);
		}
	}
	else
	{
		fprintf(stderr, _("badwolf: content-filter loaded, adding to content-manager…\n"));
		webkit_user_content_manager_add_filter(window->content_manager, filter);
		webkit_user_content_filter_unref(filter);
	}
}

static void
storeCb_finish(WebKitUserContentFilterStore *store, GAsyncResult *result, gpointer user_data)
{
	(void)store;
	struct Window *window = (struct Window *)user_data;
	GError *err           = NULL;

	WebKitUserContentFilter *filter =
	    webkit_user_content_filter_store_save_finish(window->content_store, result, &err);
	if (!filter) filters_pending = FALSE; else webkit_user_content_filter_unref(filter);

	if(filter == NULL)
	{
		if(err == NULL)
		{
			fprintf(stderr,
			        _("badwolf: failed to compile content-filters.json, err: [%d] %s\n"),
			        -1,
			        "unknown");
		}
		else
		{
			fprintf(stderr,
			        _("badwolf: failed to compile content-filters.json, err: [%d] %s\n"),
			        err->code,
			        err->message);
		}
	}
	else
	{
		webkit_user_content_filter_store_load(
		    window->content_store, "a", NULL, content_managerCb_ready, window);
	}
}

int
main(int argc, char *argv[])
{
	struct Window *window = &(struct Window){0};
	setlocale(LC_ALL, "");
	bindtextdomain(PACKAGE, DATADIR "/locale");
	bind_textdomain_codeset(PACKAGE, "UTF-8");
	textdomain(PACKAGE);

	gtk_init(&argc, &argv);
	g_set_application_name("Dark Badwolf");
	g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", TRUE, NULL);

	fprintf(stderr, _("Running Dark Badwolf version: %s\n"), version);
	fprintf(stderr,
	        _("Buildtime WebKit version: %d.%d.%d\n"),
	        WEBKIT_MAJOR_VERSION,
	        WEBKIT_MINOR_VERSION,
	        WEBKIT_MICRO_VERSION);
	fprintf(stderr,
	        _("Runtime WebKit version: %d.%d.%d\n"),
	        webkit_get_major_version(),
	        webkit_get_minor_version(),
	        webkit_get_micro_version());

	web_extensions_directory =
	    g_build_filename(g_get_user_data_dir(), "badwolf", "webkit-web-extension", NULL);
	fprintf(stderr, _("webkit-web-extension directory set to: %s\n"), web_extensions_directory);

	window->stay_signed_in_preference = load_stay_signed_in();
	window->restore_last_tabs_preference = load_restore_last_tabs();
	if(window->stay_signed_in_preference)
		window->persistent_context = create_browsing_context(window, TRUE);

	bookmarks_completion_model = bookmarks_completion_init();
	address_completion_model = bookmarks_address_suggestions_init(bookmarks_completion_model);

	window->main_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	window->notebook    = gtk_notebook_new();
	window->new_tab = gtk_button_new_from_icon_name("tab-new-symbolic", GTK_ICON_SIZE_SMALL_TOOLBAR);
	window->content_manager = webkit_user_content_manager_new();

	static const char cookie_script[] = {
#include "cookies.inc"
	    , 0
	};
	WebKitUserScript *consent = webkit_user_script_new_for_world(
	    cookie_script, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES, WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_END,
	    "cookie-consent", NULL, NULL);
	webkit_user_content_manager_add_script(window->content_manager, consent);
	webkit_user_script_unref(consent);

	gchar *contentFilterPath =
	    g_build_filename(g_get_user_config_dir(), g_get_prgname(), "content-filters.json", NULL);
	if (!g_file_test(contentFilterPath, G_FILE_TEST_EXISTS))
	{
		g_free(contentFilterPath);
		contentFilterPath = g_build_filename(DATADIR, "content-filters.json", NULL);
	}
	GFile *contentFilterFile = g_file_new_for_path(contentFilterPath);
	fprintf(stderr, _("content-filters file set to: %s\n"), contentFilterPath);

	gchar *filtersPath = g_build_filename(g_get_user_cache_dir(), g_get_prgname(), "filters", NULL);
	window->content_store = webkit_user_content_filter_store_new(filtersPath);

	webkit_user_content_filter_store_save_from_file(window->content_store,
	                                                "a",
	                                                contentFilterFile,
	                                                NULL,
	                                                (GAsyncReadyCallback)storeCb_finish,
	                                                window);

	while (filters_pending) g_main_context_iteration(NULL, TRUE);
	gtk_window_set_default_size(
	    GTK_WINDOW(window->main_window), BADWOLF_DEFAULT_WIDTH, BADWOLF_DEFAULT_HEIGHT);
	gtk_window_set_role(GTK_WINDOW(window->main_window), "browser");
	gtk_window_set_icon_name(GTK_WINDOW(window->main_window), "badwolf");

	gchar *provider_path_app = g_build_filename(DATADIR, "interface.css", NULL);
	if(access(provider_path_app, R_OK) == 0)
	{
		GtkCssProvider *css_provider_app = gtk_css_provider_new();
		gtk_css_provider_load_from_path(css_provider_app, provider_path_app, NULL);
		gtk_style_context_add_provider_for_screen(
		    gtk_widget_get_screen(GTK_WIDGET(window->main_window)),
		    GTK_STYLE_PROVIDER(css_provider_app),
		    GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
	}
	g_free(provider_path_app);

	gchar *provider_path_user =
	    g_build_filename(g_get_user_data_dir(), "badwolf", "interface.css", NULL);
	if(access(provider_path_user, R_OK) == 0)
	{
		GtkCssProvider *css_provider_user = gtk_css_provider_new();
		gtk_css_provider_load_from_path(css_provider_user, provider_path_user, NULL);
		gtk_style_context_add_provider_for_screen(
		    gtk_widget_get_screen(GTK_WIDGET(window->main_window)),
		    GTK_STYLE_PROVIDER(css_provider_user),
		    GTK_STYLE_PROVIDER_PRIORITY_USER);
	}
	g_free(provider_path_user);

	gtk_widget_set_tooltip_text(window->new_tab, _("Open new tab"));

	gtk_notebook_set_action_widget(GTK_NOTEBOOK(window->notebook), window->new_tab, GTK_PACK_END);
	gtk_notebook_set_scrollable(GTK_NOTEBOOK(window->notebook), TRUE);
	gtk_notebook_set_tab_pos(GTK_NOTEBOOK(window->notebook), BADWOLF_TAB_POSITION);
	gtk_notebook_popup_enable(GTK_NOTEBOOK(window->notebook));

	GtkWidget *layout = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_pack_start(GTK_BOX(layout), browser_menu(window), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(layout), bookmark_toolbar(window), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(layout), window->notebook, TRUE, TRUE, 0);
	gtk_container_add(GTK_CONTAINER(window->main_window), layout);
	gtk_widget_queue_draw(window->notebook);


	g_signal_connect(
	    window->main_window, "key-press-event", G_CALLBACK(main_windowCb_key_press_event), window);

	g_signal_connect(window->main_window, "delete-event", G_CALLBACK(main_windowCb_delete_event), window);
	g_signal_connect(window->main_window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
	g_signal_connect(window->new_tab, "clicked", G_CALLBACK(new_tabCb_clicked), window);
	g_signal_connect(window->notebook, "switch-page", G_CALLBACK(notebookCb_switch__page), window);

	gtk_window_maximize(GTK_WINDOW(window->main_window));
	gtk_widget_show(window->new_tab);
	gtk_widget_show_all(window->main_window);

	if(argc > 1)
	{
		for(int i = 1; i < argc; ++i)
			badwolf_new_tab(GTK_NOTEBOOK(window->notebook), new_browser(window, argv[i], NULL), FALSE);
		gtk_notebook_set_current_page(GTK_NOTEBOOK(window->notebook), 0);
	}
	else if(window->restore_last_tabs_preference)
		restore_session_tabs(window);
	else
		gtk_button_clicked(GTK_BUTTON(window->new_tab));

	focus_current_location(GTK_NOTEBOOK(window->notebook));
	gtk_main();

	g_clear_object(&window->persistent_context);
	bookmarks_address_suggestions_clear();
	g_object_unref(bookmarks_completion_model);

#if 0
	/* TRANSLATOR Ignore this entry. Done for forcing Unicode in xgettext. */
	_("ø");
#endif

	return 0;
}
