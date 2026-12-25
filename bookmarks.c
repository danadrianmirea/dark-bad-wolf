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
	gchar *buffer;
	gchar *pattern;
	gboolean result;

	pattern = g_strdup_printf("*%s*", key);

	gtk_tree_model_get(gtk_entry_completion_get_model(completion), iter, 0, &buffer, -1);
	result = g_pattern_match_simple(pattern, buffer);

	g_free(buffer);
	g_free(pattern);
	return result;
}

void
bookmarks_completion_setup(GtkEntryCompletion *location_completion, GtkTreeModel *tree_model)
{
	gtk_entry_completion_set_model(location_completion, tree_model);
	gtk_entry_completion_set_text_column(location_completion, 0);
	gtk_entry_completion_set_match_func(location_completion, location_completion_matches, NULL, NULL);
	gtk_entry_completion_set_inline_selection(location_completion, BADWOLF_LOCATION_INLINE_SELECTION);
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
save_bookmark(GtkTreeModel *model, const gchar *uri, const gchar *title, GError **error)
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
		if(ok) goto done;
	}
	else if(errno == ENOENT)
	{
		doc = xmlNewDoc(BAD_CAST "1.0");
		xmlNodePtr root = xmlNewNode(NULL, BAD_CAST "xbel");
		xmlDocSetRootElement(doc, root);
		xmlNewProp(root, BAD_CAST "version", BAD_CAST "1.0");
	}
	else goto invalid;

	xmlNodePtr entry = xmlNewChild(xmlDocGetRootElement(doc), NULL, BAD_CAST "bookmark", NULL);
	xmlNewProp(entry, BAD_CAST "href", BAD_CAST uri);
	xmlNewTextChild(entry, NULL, BAD_CAST "title", BAD_CAST (*title ? title : uri));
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
	if(ok && !contains_uri(model, uri))
		gtk_list_store_insert_with_values(GTK_LIST_STORE(model), NULL, -1, 0, uri, 1, title, -1);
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
	GtkWidget *address = gtk_label_new(uri);
	gtk_label_set_ellipsize(GTK_LABEL(address), PANGO_ELLIPSIZE_MIDDLE);
	gtk_label_set_selectable(GTK_LABEL(address), TRUE);
	gtk_widget_set_size_request(name, 380, -1);
	gtk_container_add(GTK_CONTAINER(box), name);
	gtk_container_add(GTK_CONTAINER(box), address);
	gtk_widget_show_all(dialog);
	gtk_widget_grab_focus(name);
	if(gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
	{
		g_autoptr(GError) error = NULL;
		if(!save_bookmark(model, uri, gtk_entry_get_text(GTK_ENTRY(name)), &error))
		{
			GtkWidget *message = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL,
			    GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", error->message);
			gtk_dialog_run(GTK_DIALOG(message));
			gtk_widget_destroy(message);
		}
	}
	gtk_widget_destroy(dialog);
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
	refresh_star(button);
	return button;
}
