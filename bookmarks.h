#include <gtk/gtk.h>
GtkTreeModel *bookmarks_completion_init();
void bookmarks_completion_setup(GtkEntryCompletion *location_completion, GtkTreeModel *tree_model);
GtkWidget *bookmark_button_new(GtkTreeModel *model, GtkWidget *view);
gboolean bookmarks_remove(GtkTreeModel *model, const gchar *uri, GError **error);
void bookmarks_edit(GtkWindow *parent, GtkTreeModel *model);
void bookmarks_import_browser(GtkWindow *parent, GtkTreeModel *model);
gchar *bookmarks_show_history(GtkWindow *parent);
void bookmarks_record_visit(const gchar *url, const gchar *title);
GtkTreeModel *bookmarks_address_suggestions_init(GtkTreeModel *bookmarks);
void bookmarks_address_suggestions_clear(void);
