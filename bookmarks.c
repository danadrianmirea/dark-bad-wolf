#include "bookmarks.h"

#include "badwolf.h"
#include "config.h"

#include <glib/gi18n.h>   /* _() and other internationalization/localization helpers */
#include <glib/gprintf.h> /* g_fprintf() */
#include <gtk/gtk.h>
#include <libxml/xinclude.h>
#include <libxml/xpath.h>
#include <unistd.h> /* access() */

static gboolean
location_completion_matches(GtkEntryCompletion *completion,
                            const gchar *key,
                            GtkTreeIter *iter,
                            gpointer user_data)
{
	(void)user_data;
	g_autofree gchar *searchable = NULL;
	gtk_tree_model_get(gtk_entry_completion_get_model(completion), iter, 1, &searchable, -1);
	return searchable && strstr(searchable, key) != NULL;
}

#define URL_PREVIEW_CHARS 72

static void
render_url_preview(GtkCellLayout *layout, GtkCellRenderer *renderer, GtkTreeModel *model,
                   GtkTreeIter *row, gpointer data)
{
	(void)layout;
	(void)data;
	g_autofree gchar *url = NULL;
	gtk_tree_model_get(model, row, 0, &url, -1);
	g_autofree gchar *preview = NULL;
	if(url && g_utf8_strlen(url, -1) > URL_PREVIEW_CHARS)
	{
		g_autofree gchar *start = g_utf8_substring(url, 0, URL_PREVIEW_CHARS - 1);
		preview = g_strconcat(start, "…", NULL);
	}
	g_object_set(renderer, "text", preview ? preview : url, NULL);
}

void
bookmarks_completion_setup(GtkEntryCompletion *location_completion, GtkTreeModel *tree_model)
{
	gtk_entry_completion_set_model(location_completion, tree_model);
	gtk_entry_completion_set_text_column(location_completion, 0);
	gtk_entry_completion_set_match_func(location_completion, location_completion_matches, NULL, NULL);
	/* Keep the typed text visible while moving through popup matches. */
	gtk_entry_completion_set_inline_selection(location_completion, FALSE);
	/* Use the address bar width rather than GTK’s ellipsis-sized minimum. */
	gtk_entry_completion_set_popup_set_width(location_completion, TRUE);
	GList *cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(location_completion));
	for(GList *cell = cells; cell; cell = cell->next)
	{
		GtkCellRenderer *renderer = cell->data;
		g_object_set(renderer, "ellipsize", PANGO_ELLIPSIZE_END,
		             "max-width-chars", URL_PREVIEW_CHARS, "xalign", 0.0f, NULL);
		gtk_cell_layout_set_cell_data_func(GTK_CELL_LAYOUT(location_completion), renderer,
		                                 render_url_preview, NULL, NULL);
	}
	g_list_free(cells);
}

static void
location_completion_cleanup(xmlXPathObjectPtr xpathObj, xmlXPathContextPtr xpathCtx, xmlDocPtr doc)
{
	if(xpathObj != NULL) xmlXPathFreeObject(xpathObj);
	if(xpathCtx != NULL) xmlXPathFreeContext(xpathCtx);
	if(doc != NULL) xmlFreeDoc(doc);
}

static void
load_xpath_results(GtkListStore *list_store, xmlNodeSetPtr nodes)
{
	GtkTreeIter iter;
	int size;

	size = (nodes) ? nodes->nodeNr : 0;

	g_fprintf(stderr, _("Bookmarks: Found %d bookmarks.\n"), size);
	for(int i = 0; i < size; i++)
		if(nodes->nodeTab[i])
		{
			xmlChar *url = xmlXPathCastNodeToString(nodes->nodeTab[i]);
			xmlChar *title = NULL;
			for(xmlNodePtr child = nodes->nodeTab[i]->parent->children; child; child = child->next)
			{
				if(child->type == XML_ELEMENT_NODE && xmlStrEqual(child->name, BAD_CAST "title"))
				{
					title = xmlNodeGetContent(child);
					break;
				}
			}
			gtk_list_store_insert_with_values(list_store, &iter, -1, 0, url, 1, title, -1);
			xmlFree(title);
			xmlFree(url);
		}
}

GtkTreeModel *
bookmarks_completion_init()
{
	const xmlChar *xpathExpr = (const xmlChar *)"//bookmark/@href";
	g_autofree char *filename = g_build_filename(g_get_user_data_dir(), "badwolf", "bookmarks.xbel", NULL);
	xmlDocPtr doc  = NULL;
	xmlXPathContextPtr xpathCtx = NULL;
	xmlXPathObjectPtr xpathObj  = NULL;
	GtkListStore *list_store    = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING);

	if(access(filename, R_OK) != 0)
	{
		g_fprintf(stderr, _("Bookmarks: No loadable file found at %s\n"), filename);
		return GTK_TREE_MODEL(list_store);
	}

	g_fprintf(stderr, _("Bookmarks: loading at %s\n"), filename);
	doc = xmlParseFile(filename);
	if(doc == NULL)
	{
		g_fprintf(stderr, _("Bookmarks: unable to parse file \"%s\"\n"), filename);
		location_completion_cleanup(xpathObj, xpathCtx, doc);
		return GTK_TREE_MODEL(list_store);
	}

	xmlXIncludeProcess(doc);

	xpathCtx = xmlXPathNewContext(doc);
	if(xpathCtx == NULL)
	{
		g_fprintf(stderr, _("Bookmarks: unable to create new XPath context\n"));
		location_completion_cleanup(xpathObj, xpathCtx, doc);
		return GTK_TREE_MODEL(list_store);
	}

	xpathObj = xmlXPathEvalExpression(xpathExpr, xpathCtx);
	if(xpathObj == NULL)
	{
		g_fprintf(stderr, _("Bookmarks: unable to evaluate XPath expression \"%s\"\n"), xpathExpr);
		location_completion_cleanup(xpathObj, xpathCtx, doc);
		return GTK_TREE_MODEL(list_store);
	}

	load_xpath_results(list_store, xpathObj->nodesetval);

	location_completion_cleanup(xpathObj, xpathCtx, doc);

	g_fprintf(stderr, _("Bookmarks: Done.\n"));

	return GTK_TREE_MODEL(list_store);
}
#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <stdlib.h>

static gboolean
contains_uri(GtkTreeModel *model, const gchar *uri)
{
	GtkTreeIter iter;
	for(gboolean valid = gtk_tree_model_get_iter_first(model, &iter); valid;
	    valid = gtk_tree_model_iter_next(model, &iter))
	{
		g_autofree gchar *value = NULL;
		gtk_tree_model_get(model, &iter, 0, &value, -1);
		if(g_strcmp0(value, uri) == 0) return TRUE;
	}
	return FALSE;
}

static gboolean
save_bookmark(GtkTreeModel *model, const gchar *uri, const gchar *title,
              const gchar *previous_uri, GtkTreeIter *row, GError **error)
{
	g_autofree gchar *dir = g_build_filename(g_get_user_data_dir(), "badwolf", NULL);
	g_autofree gchar *path = g_build_filename(dir, "bookmarks.xbel", NULL);
	g_autofree gchar *target = NULL;
	xmlDocPtr doc = NULL;
	xmlChar *data = NULL;
	int length = 0, fd = -1;
	gboolean ok = FALSE;

	if(g_mkdir_with_parents(dir, 0700) < 0 || (fd = open(dir, O_RDONLY)) < 0 ||
	   flock(fd, LOCK_EX) < 0)
	{
		g_set_error_literal(error, G_FILE_ERROR, g_file_error_from_errno(errno), g_strerror(errno));
		goto done;
	}

	/* Read again under the lock so other browser processes' additions survive. */
	if(g_file_test(path, G_FILE_TEST_IS_SYMLINK))
	{
		target = realpath(path, NULL);
		if(!target) goto invalid;
	}
	const gchar *file = target ? target : path;
	if(access(file, F_OK) == 0)
	{
		doc = xmlReadFile(file, NULL, XML_PARSE_NONET);
		xmlNodePtr root = doc ? xmlDocGetRootElement(doc) : NULL;
		if(!root || !xmlStrEqual(root->name, BAD_CAST "xbel")) goto invalid;

		/* Expand includes only in a copy used for duplicate detection. */
		xmlDocPtr copy = xmlCopyDoc(doc, 1);
		if(!copy) goto invalid;
		int included = xmlXIncludeProcessFlags(copy, XML_PARSE_NONET);
		xmlXPathContextPtr ctx = xmlXPathNewContext(copy);
		xmlXPathObjectPtr urls = ctx ? xmlXPathEvalExpression(BAD_CAST "//bookmark/@href", ctx) : NULL;
		if(included < 0 || !urls)
		{
			location_completion_cleanup(urls, ctx, copy);
			goto invalid;
		}
		xmlNodeSetPtr nodes = urls->nodesetval;
		for(int i = 0; nodes && i < nodes->nodeNr; i++)
		{
			xmlChar *value = xmlNodeGetContent(nodes->nodeTab[i]);
			ok = xmlStrEqual(value, BAD_CAST uri);
			xmlFree(value);
			if(ok) break;
		}
		location_completion_cleanup(urls, ctx, copy);
		if(ok && !previous_uri) goto done;
		if(ok && strcmp(previous_uri, uri) != 0)
		{
			ok = FALSE;
			g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_EXIST,
			                    _("That URL is already bookmarked."));
			goto done;
		}
		ok = FALSE;
	}
	else if(errno == ENOENT && !previous_uri)
	{
		doc = xmlNewDoc(BAD_CAST "1.0");
		xmlNodePtr root = xmlNewNode(NULL, BAD_CAST "xbel");
		xmlDocSetRootElement(doc, root);
		xmlNewProp(root, BAD_CAST "version", BAD_CAST "1.0");
	}
	else goto invalid;

	xmlNodePtr entry = NULL;
	if(previous_uri)
	{
		xmlXPathContextPtr ctx = xmlXPathNewContext(doc);
		xmlXPathObjectPtr urls = ctx ? xmlXPathEvalExpression(BAD_CAST "//bookmark/@href", ctx) : NULL;
		xmlNodeSetPtr nodes = urls ? urls->nodesetval : NULL;
		int matches = 0;
		for(int i = 0; nodes && i < nodes->nodeNr; i++)
		{
			xmlChar *value = xmlNodeGetContent(nodes->nodeTab[i]);
			if(xmlStrEqual(value, BAD_CAST previous_uri))
			{
				entry = nodes->nodeTab[i]->parent;
				matches++;
			}
			xmlFree(value);
		}
		location_completion_cleanup(urls, ctx, NULL);
		if(matches != 1)
		{
			g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
			    _("This bookmark is missing, duplicated, or stored in an included file."));
			goto done;
		}
	}
	else entry = xmlNewChild(xmlDocGetRootElement(doc), NULL, BAD_CAST "bookmark", NULL);

	xmlSetProp(entry, BAD_CAST "href", BAD_CAST uri);
	xmlNodePtr name = entry->children;
	while(name && (name->type != XML_ELEMENT_NODE || !xmlStrEqual(name->name, BAD_CAST "title")))
		name = name->next;
	if(!name) name = xmlNewChild(entry, NULL, BAD_CAST "title", NULL);
	xmlNodeSetContent(name, NULL);
	xmlAddChild(name, xmlNewText(BAD_CAST (*title ? title : uri)));
	xmlDocDumpFormatMemoryEnc(doc, &data, &length, "UTF-8", 1);
	if(!data || length <= 0) goto invalid;
	ok = g_file_set_contents_full(file, (char *)data, length, G_FILE_SET_CONTENTS_CONSISTENT, 0600, error);
	goto done;

invalid:
	g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, _("Cannot safely update %s"), path);
done:
	if(fd >= 0) close(fd);
	xmlFree(data);
	if(doc) xmlFreeDoc(doc);
	if(ok && row)
		gtk_list_store_set(GTK_LIST_STORE(model), row, 0, uri, 1, title, -1);
	else if(ok && !contains_uri(model, uri))
		gtk_list_store_insert_with_values(GTK_LIST_STORE(model), NULL, -1, 0, uri, 1, title, -1);
	return ok;
}

gboolean
bookmarks_remove(GtkTreeModel *model, const gchar *uri, GError **error)
{
	g_autofree gchar *dir = g_build_filename(g_get_user_data_dir(), "badwolf", NULL);
	g_autofree gchar *path = g_build_filename(dir, "bookmarks.xbel", NULL);
	g_autofree gchar *target = NULL;
	xmlDocPtr doc = NULL;
	xmlChar *data = NULL;
	int length = 0, fd = -1;
	gboolean ok = FALSE;

	if(g_mkdir_with_parents(dir, 0700) < 0 || (fd = open(dir, O_RDONLY)) < 0 ||
	   flock(fd, LOCK_EX) < 0)
	{
		g_set_error_literal(error, G_FILE_ERROR, g_file_error_from_errno(errno), g_strerror(errno));
		goto done;
	}

	if(g_file_test(path, G_FILE_TEST_IS_SYMLINK))
	{
		target = realpath(path, NULL);
		if(!target) goto invalid;
	}
	const gchar *file = target ? target : path;
	if(access(file, F_OK) != 0) goto invalid;
	doc = xmlReadFile(file, NULL, XML_PARSE_NONET);
	xmlNodePtr root = doc ? xmlDocGetRootElement(doc) : NULL;
	if(!root || !xmlStrEqual(root->name, BAD_CAST "xbel")) goto invalid;

	xmlXPathContextPtr ctx = xmlXPathNewContext(doc);
	xmlXPathObjectPtr urls = ctx ? xmlXPathEvalExpression(BAD_CAST "//bookmark/@href", ctx) : NULL;
	xmlNodeSetPtr nodes = urls ? urls->nodesetval : NULL;
	xmlNodePtr entry = NULL;
	int matches = 0;
	for(int i = 0; nodes && i < nodes->nodeNr; i++)
	{
		xmlChar *value = xmlNodeGetContent(nodes->nodeTab[i]);
		if(xmlStrEqual(value, BAD_CAST uri))
		{
			entry = nodes->nodeTab[i]->parent;
			matches++;
		}
		xmlFree(value);
	}
	location_completion_cleanup(urls, ctx, NULL);
	if(matches != 1)
	{
		g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
		    _("This bookmark is missing, duplicated, or stored in an included file."));
		goto done;
	}

	xmlUnlinkNode(entry);
	xmlFreeNode(entry);
	xmlDocDumpFormatMemoryEnc(doc, &data, &length, "UTF-8", 1);
	if(!data || length <= 0) goto invalid;
	ok = g_file_set_contents_full(file, (char *)data, length, G_FILE_SET_CONTENTS_CONSISTENT, 0600, error);
	goto done;

invalid:
	g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, _("Cannot safely update %s"), path);
done:
	if(fd >= 0) close(fd);
	xmlFree(data);
	if(doc) xmlFreeDoc(doc);
	if(ok)
	{
		GtkTreeIter row;
		for(gboolean valid = gtk_tree_model_get_iter_first(model, &row); valid;
		    valid = gtk_tree_model_iter_next(model, &row))
		{
			g_autofree gchar *value = NULL;
			gtk_tree_model_get(model, &row, 0, &value, -1);
			if(g_strcmp0(value, uri) == 0)
			{
				gtk_list_store_remove(GTK_LIST_STORE(model), &row);
				break;
			}
		}
	}
	return ok;
}

static void
refresh_star(GtkWidget *button)
{
	WebKitWebView *view = g_object_get_data(G_OBJECT(button), "view");
	GtkTreeModel *model = g_object_get_data(G_OBJECT(button), "model");
	const gchar *uri = webkit_web_view_get_uri(view);
	gboolean saved = uri && contains_uri(model, uri);
	gtk_button_set_label(GTK_BUTTON(button), saved ? "★" : "☆");
	gtk_widget_set_sensitive(button, uri && *uri && !saved);
	gtk_widget_set_tooltip_text(button, saved ? _("Bookmarked") : _("Bookmark this page (Ctrl+D)"));
}

static void
bookmark_clicked(GtkWidget *button, gpointer unused)
{
	(void)unused;
	if(!gtk_widget_get_sensitive(button)) return;
	WebKitWebView *view = g_object_get_data(G_OBJECT(button), "view");
	GtkTreeModel *model = g_object_get_data(G_OBJECT(button), "model");
	g_autofree gchar *uri = g_strdup(webkit_web_view_get_uri(view));
	const gchar *title = webkit_web_view_get_title(view);
	GtkWindow *parent = GTK_WINDOW(gtk_widget_get_toplevel(button));
	GtkWidget *dialog = gtk_dialog_new_with_buttons(_("Bookmark this page"), parent,
	    GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, _("_Cancel"), GTK_RESPONSE_CANCEL,
	    _("_Save"), GTK_RESPONSE_ACCEPT, NULL);
	GtkWidget *box = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
	gtk_container_set_border_width(GTK_CONTAINER(box), 12);
	gtk_box_set_spacing(GTK_BOX(box), 8);
	GtkWidget *name = gtk_entry_new();
	gtk_entry_set_text(GTK_ENTRY(name), title && *title ? title : uri);
	gtk_entry_set_activates_default(GTK_ENTRY(name), TRUE);
	gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
	GtkWidget *address = gtk_entry_new();
	gtk_entry_set_text(GTK_ENTRY(address), uri);
	gtk_entry_set_input_purpose(GTK_ENTRY(address), GTK_INPUT_PURPOSE_URL);
	gtk_entry_set_activates_default(GTK_ENTRY(address), TRUE);
	GtkWidget *name_label = gtk_label_new_with_mnemonic(_("_Name"));
	GtkWidget *url_label = gtk_label_new_with_mnemonic(_("_URL"));
	gtk_label_set_mnemonic_widget(GTK_LABEL(name_label), name);
	gtk_label_set_mnemonic_widget(GTK_LABEL(url_label), address);
	gtk_widget_set_size_request(name, 380, -1);
	gtk_container_add(GTK_CONTAINER(box), name_label);
	gtk_container_add(GTK_CONTAINER(box), name);
	gtk_container_add(GTK_CONTAINER(box), url_label);
	gtk_container_add(GTK_CONTAINER(box), address);
	gtk_widget_show_all(dialog);
	gtk_widget_grab_focus(name);
	if(gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
	{
		g_autoptr(GError) error = NULL;
		if(!save_bookmark(model, gtk_entry_get_text(GTK_ENTRY(address)),
		                  gtk_entry_get_text(GTK_ENTRY(name)), NULL, NULL, &error))
		{
			GtkWidget *message = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL,
			    GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", error->message);
			gtk_dialog_set_default_response(GTK_DIALOG(message), GTK_RESPONSE_CLOSE);
			gtk_dialog_run(GTK_DIALOG(message));
			gtk_widget_destroy(message);
		}
	}
	gtk_widget_destroy(dialog);
}

static void
bookmark_row_changed(GtkTreeModel *model, GtkTreePath *path, GtkTreeIter *row, GtkWidget *button)
{
	(void)model;
	(void)path;
	(void)row;
	refresh_star(button);
}

GtkWidget *
bookmark_button_new(GtkTreeModel *model, GtkWidget *view)
{
	GtkWidget *button = gtk_button_new();
	g_object_set_data(G_OBJECT(button), "view", view);
	g_object_set_data(G_OBJECT(button), "model", model);
	g_signal_connect(button, "clicked", G_CALLBACK(bookmark_clicked), NULL);
	g_signal_connect_object(view, "notify::uri", G_CALLBACK(refresh_star), button, G_CONNECT_SWAPPED);
	g_signal_connect_object(model, "row-inserted", G_CALLBACK(refresh_star), button, G_CONNECT_SWAPPED);
	g_signal_connect_object(model, "row-deleted", G_CALLBACK(refresh_star), button, G_CONNECT_SWAPPED);
	g_signal_connect_object(model, "row-changed", G_CALLBACK(bookmark_row_changed), button, 0);
	refresh_star(button);
	return button;
}

struct BookmarkEditor
{
	GtkWidget *name;
	GtkWidget *url;
};

static void
select_bookmark(GtkComboBox *combo, gpointer data)
{
	struct BookmarkEditor *editor = data;
	GtkTreeIter row;
	if(!gtk_combo_box_get_active_iter(combo, &row)) return;
	g_autofree gchar *name = NULL;
	g_autofree gchar *url = NULL;
	gtk_tree_model_get(gtk_combo_box_get_model(combo), &row, 0, &url, 1, &name, -1);
	gtk_entry_set_text(GTK_ENTRY(editor->name), name ? name : "");
	gtk_entry_set_text(GTK_ENTRY(editor->url), url);
}

void
bookmarks_edit(GtkWindow *parent, GtkTreeModel *model)
{
	GtkWidget *dialog = gtk_dialog_new_with_buttons(_("Edit Bookmarks"), parent,
	    GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
	    _("_Close"), GTK_RESPONSE_CLOSE, _("_Save"), GTK_RESPONSE_ACCEPT, NULL);
	gtk_window_set_default_size(GTK_WINDOW(dialog), 540, -1);
	GtkWidget *box = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
	gtk_container_set_border_width(GTK_CONTAINER(box), 12);
	gtk_box_set_spacing(GTK_BOX(box), 6);
	GtkWidget *combo = gtk_combo_box_new_with_model(model);
	GtkCellRenderer *renderer = gtk_cell_renderer_text_new();
	g_object_set(renderer, "ellipsize", PANGO_ELLIPSIZE_END, "max-width-chars", 65, NULL);
	gtk_cell_layout_pack_start(GTK_CELL_LAYOUT(combo), renderer, TRUE);
	gtk_cell_layout_set_cell_data_func(GTK_CELL_LAYOUT(combo), renderer, render_url_preview, NULL, NULL);
	struct BookmarkEditor editor = {gtk_entry_new(), gtk_entry_new()};
	gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
	gtk_entry_set_activates_default(GTK_ENTRY(editor.name), TRUE);
	gtk_entry_set_activates_default(GTK_ENTRY(editor.url), TRUE);
	GtkWidget *name_label = gtk_label_new_with_mnemonic(_("_Name"));
	GtkWidget *url_label = gtk_label_new_with_mnemonic(_("_URL"));
	gtk_label_set_mnemonic_widget(GTK_LABEL(name_label), editor.name);
	gtk_label_set_mnemonic_widget(GTK_LABEL(url_label), editor.url);
	gtk_entry_set_input_purpose(GTK_ENTRY(editor.url), GTK_INPUT_PURPOSE_URL);
	gtk_container_add(GTK_CONTAINER(box), combo);
	gtk_container_add(GTK_CONTAINER(box), name_label);
	gtk_container_add(GTK_CONTAINER(box), editor.name);
	gtk_container_add(GTK_CONTAINER(box), url_label);
	gtk_container_add(GTK_CONTAINER(box), editor.url);
	GtkWidget *status = gtk_label_new(NULL);
	gtk_label_set_line_wrap(GTK_LABEL(status), TRUE);
	gtk_container_add(GTK_CONTAINER(box), status);
	g_signal_connect(combo, "changed", G_CALLBACK(select_bookmark), &editor);
	gtk_combo_box_set_active(GTK_COMBO_BOX(combo), 0);
	if(gtk_combo_box_get_active(GTK_COMBO_BOX(combo)) < 0)
	{
		gtk_widget_set_sensitive(box, FALSE);
		gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT, FALSE);
		gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CLOSE);
		gtk_label_set_text(GTK_LABEL(status), _("No bookmarks yet"));
	}
	gtk_widget_show_all(dialog);
	while(gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
	{
		GtkTreeIter row;
		if(!gtk_combo_box_get_active_iter(GTK_COMBO_BOX(combo), &row)) break;
		g_autofree gchar *previous_uri = NULL;
		gtk_tree_model_get(model, &row, 0, &previous_uri, -1);
		g_autofree gchar *url = g_strdup(gtk_entry_get_text(GTK_ENTRY(editor.url)));
		g_autofree gchar *name = g_strdup(gtk_entry_get_text(GTK_ENTRY(editor.name)));
		g_autoptr(GError) error = NULL;
		if(!save_bookmark(model, url, name, previous_uri, &row, &error))
		{
			gtk_label_set_text(GTK_LABEL(status), error->message);
			continue;
		}
		gtk_label_set_text(GTK_LABEL(status), _("Bookmark saved."));
	}
	gtk_widget_destroy(dialog);
}

static gchar *
history_path(void)
{
	return g_build_filename(g_get_user_data_dir(), "badwolf", "imported-history.tsv", NULL);
}

static gchar *
decode_import_field(const gchar *field)
{
	gsize length;
	g_autofree guchar *bytes = g_base64_decode(field, &length);
	return g_strndup((const gchar *)bytes, length);
}

static gboolean
parse_import_line(const gchar *line, gchar **url, gchar **title)
{
	g_auto(GStrv) fields = g_strsplit(line, "\t", 3);
	if(!fields[0] || !fields[1] || !fields[2]) return FALSE;
	*url = decode_import_field(fields[1]);
	*title = decode_import_field(fields[2]);
	return **url != '\0';
}

/* Keep the existing filename so previously imported history stays available. */
static int
lock_history(const gchar *path, GError **error)
{
	g_autofree gchar *directory = g_path_get_dirname(path);
	g_autofree gchar *lock = g_strconcat(path, ".lock", NULL);
	int fd = -1;
	if(g_mkdir_with_parents(directory, 0700) == 0 &&
	   (fd = open(lock, O_CREAT | O_RDWR | O_CLOEXEC, 0600)) >= 0 &&
	   flock(fd, LOCK_EX) == 0) return fd;
	int saved_errno = errno;
	if(fd >= 0) close(fd);
	g_set_error_literal(error, G_FILE_ERROR, g_file_error_from_errno(saved_errno), g_strerror(saved_errno));
	return -1;
}

static gboolean
read_history(const gchar *path, gchar **content, GError **error)
{
	if(g_file_get_contents(path, content, NULL, error)) return TRUE;
	if(!g_error_matches(*error, G_FILE_ERROR, G_FILE_ERROR_NOENT)) return FALSE;
	g_clear_error(error);
	return TRUE;
}

/* Keep suggestions separate from the model used by the bookmark menus and editor. */
static GtkListStore *address_suggestions;
static GtkTreeModel *suggestion_bookmarks;
static guint suggestion_refresh;

static void
add_address_suggestion(const gchar *url, const gchar *title, gboolean first)
{
	g_autofree gchar *text = g_strconcat(url, " ", title ? title : "", NULL);
	g_autofree gchar *normalized = g_utf8_normalize(text, -1, G_NORMALIZE_ALL);
	if(!normalized) return;
	g_autofree gchar *folded = g_utf8_casefold(normalized, -1);
	gtk_list_store_insert_with_values(address_suggestions, NULL, first ? 0 : -1,
	                                  0, url, 1, folded, -1);
}

static gboolean
refresh_address_suggestions(gpointer unused)
{
	(void)unused;
	suggestion_refresh = 0;
	gtk_list_store_clear(address_suggestions);
	g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autofree gchar *path = history_path();
	g_autofree gchar *content = NULL;
	if(g_file_get_contents(path, &content, NULL, NULL))
	{
		g_auto(GStrv) lines = g_strsplit(content, "\n", -1);
		for(gchar **line = lines; *line; line++)
		{
			g_autofree gchar *url = NULL;
			g_autofree gchar *title = NULL;
			if(parse_import_line(*line, &url, &title) && !g_hash_table_contains(seen, url))
			{
				add_address_suggestion(url, title, FALSE);
				g_hash_table_add(seen, g_steal_pointer(&url));
			}
		}
	}
	GtkTreeIter row;
	for(gboolean valid = gtk_tree_model_get_iter_first(suggestion_bookmarks, &row); valid;
	    valid = gtk_tree_model_iter_next(suggestion_bookmarks, &row))
	{
		g_autofree gchar *url = NULL;
		g_autofree gchar *title = NULL;
		gtk_tree_model_get(suggestion_bookmarks, &row, 0, &url, 1, &title, -1);
		if(url && !g_hash_table_contains(seen, url))
		{
			add_address_suggestion(url, title, FALSE);
			g_hash_table_add(seen, g_steal_pointer(&url));
		}
	}
	return G_SOURCE_REMOVE;
}

static void
queue_suggestion_refresh(void)
{
	if(address_suggestions && !suggestion_refresh)
		suggestion_refresh = g_idle_add(refresh_address_suggestions, NULL);
}

GtkTreeModel *
bookmarks_address_suggestions_init(GtkTreeModel *bookmarks)
{
	suggestion_bookmarks = bookmarks;
	address_suggestions = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING);
	g_signal_connect(bookmarks, "row-changed", G_CALLBACK(queue_suggestion_refresh), NULL);
	g_signal_connect(bookmarks, "row-inserted", G_CALLBACK(queue_suggestion_refresh), NULL);
	g_signal_connect(bookmarks, "row-deleted", G_CALLBACK(queue_suggestion_refresh), NULL);
	refresh_address_suggestions(NULL);
	return GTK_TREE_MODEL(address_suggestions);
}

void
bookmarks_address_suggestions_clear(void)
{
	if(suggestion_refresh) g_source_remove(suggestion_refresh);
	g_clear_object(&address_suggestions);
}

static void
suggest_recent_visit(const gchar *url, const gchar *title)
{
	if(!address_suggestions) return;
	GtkTreeModel *model = GTK_TREE_MODEL(address_suggestions);
	GtkTreeIter row;
	for(gboolean valid = gtk_tree_model_get_iter_first(model, &row); valid;
	    valid = gtk_tree_model_iter_next(model, &row))
	{
		g_autofree gchar *value = NULL;
		gtk_tree_model_get(model, &row, 0, &value, -1);
		if(g_strcmp0(value, url) == 0)
		{
			gtk_list_store_remove(address_suggestions, &row);
			break;
		}
	}
	add_address_suggestion(url, title, TRUE);
}

void
bookmarks_record_visit(const gchar *url, const gchar *title)
{
	if(!url || (!g_str_has_prefix(url, "https://") && !g_str_has_prefix(url, "http://"))) return;
	g_autofree gchar *path = history_path();
	g_autoptr(GError) error = NULL;
	int fd = lock_history(path, &error);
	if(fd >= 0)
	{
		g_autofree gchar *existing = NULL;
		if(read_history(path, &existing, &error))
		{
			const gchar *name = title ? title : "";
			g_autofree gchar *encoded_url = g_base64_encode((const guchar *)url, strlen(url));
			g_autofree gchar *encoded_name = g_base64_encode((const guchar *)name, strlen(name));
			g_autoptr(GString) history = g_string_new(NULL);
			g_string_append_printf(history, "H\t%s\t%s\n", encoded_url, encoded_name);
			g_auto(GStrv) lines = g_strsplit(existing ? existing : "", "\n", -1);
			for(gchar **line = lines; *line; line++)
			{
				g_autofree gchar *old_url = NULL;
				g_autofree gchar *old_title = NULL;
				if(parse_import_line(*line, &old_url, &old_title) && strcmp(old_url, url) != 0)
					g_string_append_printf(history, "%s\n", *line);
			}
			g_file_set_contents_full(path, history->str, (gssize)history->len,
			                         G_FILE_SET_CONTENTS_CONSISTENT, 0600, &error);
		}
		close(fd);
	}
	if(error) g_warning("Could not save browsing history: %s", error->message);
	else suggest_recent_visit(url, title);
}

static void
import_message(GtkWindow *parent, GtkMessageType type, const gchar *text)
{
	GtkWidget *dialog = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
	    type, GTK_BUTTONS_CLOSE, "%s", text);
	gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CLOSE);
	gtk_dialog_run(GTK_DIALOG(dialog));
	gtk_widget_destroy(dialog);
}

static gboolean
run_browser_import(const gchar *source, const gchar *argument, gchar **output, GError **error)
{
	static const char script[] = {
#include "browser-import.inc"
	    , 0
	};
	const gchar *args[] = {"python3", "-c", script, source, argument, NULL};
	g_autofree gchar *details = NULL;
	gint status;
	if(!g_spawn_sync(NULL, (gchar **)args, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL,
	                 output, &details, &status, error)) return FALSE;
	if(g_spawn_check_wait_status(status, error)) return TRUE;
	if(details && *details)
	{
		g_clear_error(error);
		g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, details);
	}
	return FALSE;
}

struct ImportChooser
{
	GtkWidget *dialog;
	GtkComboBoxText *profiles;
	GtkLabel *status;
};

static void
find_browser_profiles(GtkComboBox *browser, gpointer data)
{
	struct ImportChooser *chooser = data;
	gtk_combo_box_text_remove_all(chooser->profiles);
	gtk_dialog_set_response_sensitive(GTK_DIALOG(chooser->dialog), GTK_RESPONSE_ACCEPT, FALSE);
	gtk_label_set_text(chooser->status, "");
	g_autofree gchar *output = NULL;
	g_autoptr(GError) error = NULL;
	if(!run_browser_import(gtk_combo_box_get_active_id(browser), "--profiles", &output, &error))
	{
		gtk_label_set_text(chooser->status, error->message);
		return;
	}
	g_auto(GStrv) lines = g_strsplit(output, "\n", -1);
	for(gchar **line = lines; *line; line++)
	{
		g_autofree gchar *folder = NULL;
		g_autofree gchar *name = NULL;
		if(!parse_import_line(*line, &folder, &name)) continue;
		g_autofree gchar *directory = g_path_get_basename(folder);
		g_autofree gchar *label = strcmp(name, directory) == 0 ? g_strdup(name) :
		    g_strdup_printf("%s (%s)", name, directory);
		gtk_combo_box_text_append(chooser->profiles, folder, label);
	}
	gtk_combo_box_set_active(GTK_COMBO_BOX(chooser->profiles), 0);
	gboolean found = gtk_combo_box_get_active(GTK_COMBO_BOX(chooser->profiles)) >= 0;
	gtk_dialog_set_response_sensitive(GTK_DIALOG(chooser->dialog), GTK_RESPONSE_ACCEPT, found);
	if(!found) gtk_label_set_text(chooser->status, _("No profiles found. You can choose a profile folder manually."));
}

void
bookmarks_import_browser(GtkWindow *parent, GtkTreeModel *model)
{
	enum { CHOOSE_FOLDER = 1 };
	GtkWidget *dialog = gtk_dialog_new_with_buttons(_("Import from Browser"), parent,
	    GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
	    _("_Cancel"), GTK_RESPONSE_CANCEL, _("Choose _Folder…"), CHOOSE_FOLDER,
	    _("_Import"), GTK_RESPONSE_ACCEPT, NULL);
	gtk_window_set_default_size(GTK_WINDOW(dialog), 460, -1);
	GtkWidget *box = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
	gtk_container_set_border_width(GTK_CONTAINER(box), 12);
	gtk_box_set_spacing(GTK_BOX(box), 8);
	GtkWidget *browser = gtk_combo_box_text_new();
	gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(browser), "firefox", "Firefox");
	gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(browser), "chrome", "Chrome");
	GtkWidget *profiles = gtk_combo_box_text_new();
	GtkWidget *label = gtk_label_new(_("Select a browser and profile"));
	GtkWidget *status_label = gtk_label_new(NULL);
	gtk_label_set_line_wrap(GTK_LABEL(status_label), TRUE);
	gtk_container_add(GTK_CONTAINER(box), label);
	gtk_container_add(GTK_CONTAINER(box), browser);
	gtk_container_add(GTK_CONTAINER(box), profiles);
	gtk_container_add(GTK_CONTAINER(box), status_label);
	struct ImportChooser chooser = {dialog, GTK_COMBO_BOX_TEXT(profiles), GTK_LABEL(status_label)};
	g_signal_connect(browser, "changed", G_CALLBACK(find_browser_profiles), &chooser);
	gtk_combo_box_set_active(GTK_COMBO_BOX(browser), 0);
	gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
	gtk_widget_show_all(dialog);
	g_autofree gchar *folder = NULL;
	g_autofree gchar *source = NULL;
	for(;;)
	{
		gint response = gtk_dialog_run(GTK_DIALOG(dialog));
		if(response == GTK_RESPONSE_ACCEPT)
		{
			folder = g_strdup(gtk_combo_box_get_active_id(GTK_COMBO_BOX(profiles)));
			break;
		}
		if(response != CHOOSE_FOLDER) break;
		GtkWidget *picker = gtk_file_chooser_dialog_new(_("Choose Profile Folder"), GTK_WINDOW(dialog),
		    GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, _("_Cancel"), GTK_RESPONSE_CANCEL,
		    _("_Import"), GTK_RESPONSE_ACCEPT, NULL);
		gtk_file_chooser_set_show_hidden(GTK_FILE_CHOOSER(picker), TRUE);
		gtk_dialog_set_default_response(GTK_DIALOG(picker), GTK_RESPONSE_ACCEPT);
		if(gtk_dialog_run(GTK_DIALOG(picker)) == GTK_RESPONSE_ACCEPT)
			folder = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(picker));
		gtk_widget_destroy(picker);
		if(folder) break;
	}
	source = g_strdup(gtk_combo_box_get_active_id(GTK_COMBO_BOX(browser)));
	gtk_widget_destroy(dialog);
	if(!folder) return;

	g_autofree gchar *output = NULL;
	g_autoptr(GError) error = NULL;
	if(!run_browser_import(source, folder, &output, &error))
	{
		import_message(parent, GTK_MESSAGE_ERROR, error->message);
		return;
	}

	g_autofree gchar *path = history_path();
	g_autofree gchar *existing = NULL;
	g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autoptr(GString) history = g_string_new(NULL);
	guint bookmark_count = 0, history_count = 0;
	int history_lock = lock_history(path, &error);
	if(history_lock < 0 || !read_history(path, &existing, &error))
	{
		if(history_lock >= 0) close(history_lock);
		import_message(parent, GTK_MESSAGE_ERROR, error->message);
		return;
	}
	g_auto(GStrv) old_lines = g_strsplit(existing ? existing : "", "\n", -1);
	for(gchar **line = old_lines; *line; line++)
	{
		g_autofree gchar *url = NULL;
		g_autofree gchar *title = NULL;
		if(parse_import_line(*line, &url, &title))
			g_hash_table_add(seen, g_steal_pointer(&url));
	}

	if(existing)
	{
		g_string_append(history, existing);
		if(history->len && history->str[history->len - 1] != '\n') g_string_append_c(history, '\n');
	}
	g_auto(GStrv) lines = g_strsplit(output, "\n", -1);
	for(gchar **line = lines; *line; line++)
	{
		g_autofree gchar *url = NULL;
		g_autofree gchar *title = NULL;
		if(!parse_import_line(*line, &url, &title)) continue;
		if(**line == 'B' && !contains_uri(model, url))
		{
			if(!save_bookmark(model, url, title, NULL, NULL, &error)) break;
			bookmark_count++;
		}
		else if(**line == 'H' && !g_hash_table_contains(seen, url))
		{
			g_hash_table_add(seen, g_steal_pointer(&url));
			g_string_append_printf(history, "%s\n", *line);
			history_count++;
		}
	}
	if(history_count && !error)
	{
		g_file_set_contents_full(path, history->str, (gssize)history->len,
		                         G_FILE_SET_CONTENTS_CONSISTENT, 0600, &error);
	}
	close(history_lock);
	if(history_count && !error) queue_suggestion_refresh();
	g_autofree gchar *summary = error ?
	    g_strdup_printf(_("Import stopped after adding %u bookmarks.\n%s"), bookmark_count, error->message) :
	    g_strdup_printf(_("Imported %u bookmarks and %u visited sites."), bookmark_count, history_count);
	import_message(parent, error ? GTK_MESSAGE_ERROR : GTK_MESSAGE_INFO, summary);
}

static void
activate_history_row(GtkTreeView *view, GtkTreePath *path, GtkTreeViewColumn *column, gpointer data)
{
	(void)view;
	(void)path;
	(void)column;
	gtk_dialog_response(GTK_DIALOG(data), GTK_RESPONSE_ACCEPT);
}

static void
history_selection_changed(GtkTreeSelection *selection, gpointer data)
{
	gtk_dialog_set_response_sensitive(GTK_DIALOG(data), GTK_RESPONSE_ACCEPT,
	                                  gtk_tree_selection_count_selected_rows(selection) > 0);
}

gchar *
bookmarks_show_history(GtkWindow *parent)
{
	g_autofree gchar *path = history_path();
	g_autofree gchar *content = NULL;
	g_autoptr(GError) error = NULL;
	if(!g_file_get_contents(path, &content, NULL, &error))
	{
		gboolean empty = g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT);
		import_message(parent, empty ? GTK_MESSAGE_INFO : GTK_MESSAGE_ERROR,
		               empty ? _("No browsing history yet.") : error->message);
		return NULL;
	}

	GtkListStore *model = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING);
	g_auto(GStrv) lines = g_strsplit(content, "\n", -1);
	for(gchar **line = lines; *line; line++)
	{
		g_autofree gchar *url = NULL;
		g_autofree gchar *title = NULL;
		if(parse_import_line(*line, &url, &title))
			gtk_list_store_insert_with_values(model, NULL, -1, 0, *title ? title : url, 1, url, -1);
	}

	GtkWidget *dialog = gtk_dialog_new_with_buttons(_("History"), parent,
	    GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
	    _("_Close"), GTK_RESPONSE_CLOSE, _("_Open"), GTK_RESPONSE_ACCEPT, NULL);
	gtk_window_set_default_size(GTK_WINDOW(dialog), 700, 420);
	gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
	gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT, FALSE);
	GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
	GtkWidget *view = gtk_tree_view_new_with_model(GTK_TREE_MODEL(model));
	g_object_unref(model);
	const gchar *headings[] = {_("Name"), _("URL")};
	for(int i = 0; i < 2; i++)
	{
		GtkCellRenderer *renderer = gtk_cell_renderer_text_new();
		g_object_set(renderer, "ellipsize", PANGO_ELLIPSIZE_END, NULL);
		GtkTreeViewColumn *column = gtk_tree_view_column_new_with_attributes(
		    headings[i], renderer, "text", i, NULL);
		gtk_tree_view_column_set_expand(column, TRUE);
		gtk_tree_view_column_set_resizable(column, TRUE);
		gtk_tree_view_append_column(GTK_TREE_VIEW(view), column);
	}
	GtkTreeSelection *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(view));
	g_signal_connect(selection, "changed", G_CALLBACK(history_selection_changed), dialog);
	g_signal_connect(view, "row-activated", G_CALLBACK(activate_history_row), dialog);
	gtk_container_add(GTK_CONTAINER(scroll), view);
	gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), scroll, TRUE, TRUE, 0);
	gtk_widget_show_all(dialog);
	gchar *url = NULL;
	GtkTreeIter row;
	if(gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT &&
	   gtk_tree_selection_get_selected(selection, NULL, &row))
		gtk_tree_model_get(GTK_TREE_MODEL(model), &row, 1, &url, -1);
	gtk_widget_destroy(dialog);
	return url;
}
