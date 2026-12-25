#include <gtk/gtk.h>
GtkTreeModel *bookmarks_completion_init();
void bookmarks_completion_setup(GtkEntryCompletion *location_completion, GtkTreeModel *tree_model);
GtkWidget *bookmark_button_new(GtkTreeModel *model, GtkWidget *view);
void bookmarks_edit(GtkWindow *parent, GtkTreeModel *model);
