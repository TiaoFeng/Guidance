#pragma once
#include "entry_record.h"
#include <QStyledItemDelegate>
#include <QTreeView>
#include <QTreeWidget>
#include <QWidget>
#include <functional>

using Item = QTreeWidgetItem;
// Tree item data roles used only by the UI layer.
enum { Body = Qt::UserRole, Pinyin, Rich, EntryFile, EntryTitle, EntryLink };

QString pronunciation(const QString &title);

class Entry : public Item {
public:
  Entry(Item *parent, const QString &title);
  void setData(int column, int role, const QVariant &value) override;
  bool operator<(const Item &other) const override;
};

// Conversion between the UI item tree and the storage entry records.
// collectEntryRecords() returns a synthetic root whose children are the
// top-level items; populateTreeFromRecords() clears rootItem and recreates
// Entry children with their roles; syncSavedEntryFields() copies the
// file/savedTitle assigned by DiaryStore::save() back into the item roles.
EntryRecord collectEntryRecords(const Item *rootItem);
void populateTreeFromRecords(const EntryRecord &root, Item *rootItem);
void syncSavedEntryFields(const EntryRecord &root, Item *rootItem);

// The last selected entry is recorded by its stable relative file
// path (entries/...), never by an absolute local path. Records are
// keyed by a hash of the data directory so switching the data
// location cannot apply one directory's selection to another's
// entries. Validation is lexical plus a containment check; the
// saved path is never opened -- restore only matches entries that
// were actually loaded into the tree.
QString validatedLastSelectedEntryFile(
    const QString &saved, const QString &dataDirectoryPath);
QString lastSelectedEntryPreferenceKey(
    const QString &dataDirectoryPath);
Item *findEntryItemByFile(Item *item, const QString &relPath);
Item *restoredLastSelectedEntry(Item *root,
                                       const QString &dataDirectoryPath);
// Persist the selection only once the diary itself has been saved
// successfully, so an unsaved session cannot leave a record pointing
// at entries that never reached disk. An empty/invalid selection
// clears this directory's record.
bool persistLastSelectedEntryFile(bool diarySaved,
                                         const QString &relPath,
                                         const QString &dataDirectoryPath);
Item *topLevelEntryAncestor(Item *item);

// Update an item's external-document link metadata and appearance. Missing,
// symlinked or forceOffline targets keep the stored link but are shown with a
// greyed icon, grey text and an offline tooltip while the entry stays loaded.
void setItemLink(Item *item, const QString &link, bool forceOffline = false);
// Move second-level entry items to the end of destination (a top-level
// notebook), preserving their relative order. Only the in-memory tree is
// changed; no file system operation is performed.
void moveEntriesToOwner(const QList<Item *> &items, Item *destination);
// Move direct children of owner in items so they are inserted before
// targetRow, where targetRow is an index in owner's child list before the
// move (0..childCount). Non-child and duplicate items are ignored; relative
// order is preserved. Returns true when the child order changed.
bool moveEntriesToRow(Item *owner, const QList<Item *> &items, int targetRow);

class TitleDelegate : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;
  void initStyleOption(QStyleOptionViewItem *option,
                       const QModelIndex &index) const override;
};

class Tree : public QTreeWidget {
public:
  Tree();
  void sortAbout();
  void jump(QChar letter);
  // The notebook column is intentionally limited to top-level rows. Hide the
  // base-class expansion helpers so no caller can reveal child documents here;
  // Branch is the only view allowed to show them.
  void expandItem(Item *item);
  void expandAll();
  void setExpanded(const QModelIndex &index, bool expand);
};

// Both columns use the same model. Only the second view can move children.
class Branch : public QTreeView {
  Tree *tree;

public:
  std::function<void()> moved;
  explicit Branch(Tree *owner);
  Item *current() const;
  void showBranch(Item *item);
  void selectItem(Item *item);

protected:
  void dropEvent(QDropEvent *event) override;
};

// Make a restored entry current in both columns: its top-level
// ancestor in the tree, and the entry itself in the branch column
// when it is not already that ancestor.
void selectRestoredEntry(Tree *tree, Branch *branch, Item *item);

class Alphabet : public QWidget {
  Tree *tree;
  const QString letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ#";
  int active = -1;
  void choose(int y);

public:
  explicit Alphabet(Tree *t);
  void mousePressEvent(QMouseEvent *e) override;
  void mouseMoveEvent(QMouseEvent *e) override;
  void mouseReleaseEvent(QMouseEvent *) override;
  void paintEvent(QPaintEvent *) override;
};
