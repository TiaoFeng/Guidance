#pragma once
#include "formatting.h"
#include <QCryptographicHash>
#include <QtWidgets>
#include <memory>
#include <unicode/translit.h>

using Item = QTreeWidgetItem;
enum { Body = Qt::UserRole, Pinyin, Rich, EntryFile, EntryTitle };

inline QString pronunciation(const QString &title) {
  static const auto converter = [] {
    UErrorCode status = U_ZERO_ERROR;
    auto result = std::unique_ptr<icu::Transliterator>(
        icu::Transliterator::createInstance("Han-Latin; Latin-ASCII; Upper",
                                            UTRANS_FORWARD, status));
    if (U_FAILURE(status))
      return std::unique_ptr<icu::Transliterator>();
    return result;
  }();
  const QString name = title.trimmed();
  if (!converter)
    return QStringLiteral("~") + name.simplified().toUpper();
  icu::UnicodeString str(name.utf16(), name.size());
  converter->transliterate(str);
  QString key = QString::fromUtf16(str.getBuffer(), str.length()).simplified();
  if (key.isEmpty() || key.front() < 'A' || key.front() > 'Z')
    key.prepend('~');
  return key;
}

class Entry : public Item {
public:
  Entry(Item *parent, const QString &title) : Item(parent) {
    setText(0, title);
    setFlags(flags() | Qt::ItemIsEditable);
  }
  void setData(int column, int role, const QVariant &value) override {
    if (role == Qt::EditRole || role == Qt::DisplayRole)
      Item::setData(column, Pinyin, pronunciation(value.toString()));
    Item::setData(column, role, value);
  }
  bool operator<(const Item &other) const override {
    auto a = data(0, Pinyin).toString(), b = other.data(0, Pinyin).toString();
    return a == b ? text(0) < other.text(0) : a < b;
  }
};

// The last selected entry is recorded by its stable relative file
// path (entries/...), never by an absolute local path. Records are
// keyed by a hash of the data directory so switching the data
// location cannot apply one directory's selection to another's
// entries. Validation is lexical plus a containment check; the
// saved path is never opened -- restore only matches entries that
// were actually loaded into the tree.
inline QString validatedLastSelectedEntryFile(
    const QString &saved, const QString &dataDirectoryPath) {
  if (saved.isEmpty() || saved.contains(QChar('\\')))
    return {};
  const QString clean = QDir::cleanPath(saved);
  if (clean.isEmpty() || clean == QStringLiteral(".") ||
      QDir::isAbsolutePath(clean) || clean == QStringLiteral("..") ||
      clean.startsWith(QStringLiteral("../")) ||
      !clean.startsWith(QStringLiteral("entries/")))
    return {};
  if (clean.mid(8).isEmpty())
    return {};
  if (!dataDirectoryPath.isEmpty() &&
      !pathInsideDirectory(dataDirectoryPath,
                           QDir(dataDirectoryPath).filePath(clean)))
    return {};
  return clean;
}
inline QString lastSelectedEntryPreferenceKey(
    const QString &dataDirectoryPath) {
  QString cleaned = QDir::cleanPath(
      QFileInfo(dataDirectoryPath).absoluteFilePath());
  const QString canonical = QFileInfo(cleaned).canonicalFilePath();
  if (!canonical.isEmpty())
    cleaned = QDir::cleanPath(canonical);
#if defined(Q_OS_WIN)
  cleaned = cleaned.toCaseFolded();
#endif
  const QString hash = QString::fromLatin1(
      QCryptographicHash::hash(cleaned.toUtf8(), QCryptographicHash::Sha256)
          .toHex());
  return QStringLiteral("lastSelectedEntry/%1").arg(hash);
}
inline Item *findEntryItemByFile(Item *item, const QString &relPath) {
  if (!item || relPath.isEmpty())
    return nullptr;
  if (QDir::cleanPath(item->data(0, EntryFile).toString()) == relPath)
    return item;
  for (int i = 0; i < item->childCount(); ++i)
    if (auto *found = findEntryItemByFile(item->child(i), relPath))
      return found;
  return nullptr;
}
inline Item *restoredLastSelectedEntry(Item *root,
                                       const QString &dataDirectoryPath) {
  if (!root)
    return nullptr;
  const QString saved = preferences()
                            .value(lastSelectedEntryPreferenceKey(
                                dataDirectoryPath))
                            .toString();
  const QString valid =
      validatedLastSelectedEntryFile(saved, dataDirectoryPath);
  if (valid.isEmpty())
    return nullptr;
  return findEntryItemByFile(root, valid);
}
// Persist the selection only once the diary itself has been saved
// successfully, so an unsaved session cannot leave a record pointing
// at entries that never reached disk. An empty/invalid selection
// clears this directory's record.
inline bool persistLastSelectedEntryFile(bool diarySaved,
                                         const QString &relPath,
                                         const QString &dataDirectoryPath) {
  if (!diarySaved)
    return false;
  const QString key = lastSelectedEntryPreferenceKey(dataDirectoryPath);
  const QString valid =
      validatedLastSelectedEntryFile(relPath, dataDirectoryPath);
  if (valid.isEmpty()) {
    preferences().remove(key);
    preferences().sync();
    return false;
  }
  preferences().setValue(key, valid);
  preferences().sync();
  return true;
}
inline Item *topLevelEntryAncestor(Item *item) {
  if (!item)
    return nullptr;
  while (item->parent())
    item = item->parent();
  return item;
}

class TitleDelegate : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;
  void initStyleOption(QStyleOptionViewItem *option,
                       const QModelIndex &index) const override {
    QStyledItemDelegate::initStyleOption(option, index);
    if (option->text.isEmpty())
      option->text = "未命名";
    if (!index.parent().isValid())
      option->text = "关于 " + option->text + "......";
  }
};

class Tree : public QTreeWidget {
public:
  Tree() {
    setHeaderHidden(true);
    setRootIsDecorated(true);
    setItemsExpandable(true);
    setIndentation(14);
    setItemDelegate(new TitleDelegate(this));
    setEditTriggers(DoubleClicked | EditKeyPressed);
    setExpandsOnDoubleClick(false);
    connect(itemDelegate(), &QAbstractItemDelegate::commitData, this,
            [this] { QTimer::singleShot(0, this, [this] { sortAbout(); }); });
  }
  void sortAbout() { invisibleRootItem()->sortChildren(0, Qt::AscendingOrder); }
  void jump(QChar letter) {
    for (int i = 0; i < topLevelItemCount(); ++i) {
      auto *item = topLevelItem(i);
      if (!item->data(0, Pinyin).toString().startsWith(letter))
        continue;
      setCurrentItem(item);
      scrollToItem(item, PositionAtTop);
      return;
    }
  }
};

// Both columns use the same model. Only the second view can move children.
class Branch : public QTreeView {
  Tree *tree;

public:
  std::function<void()> moved;
  explicit Branch(Tree *owner) : tree(owner) {
    setModel(tree->model());
    setHeaderHidden(true);
    setItemDelegate(new TitleDelegate(this));
    setEditTriggers(DoubleClicked | EditKeyPressed);
    setExpandsOnDoubleClick(false);
    setDragDropMode(InternalMove);
    setDefaultDropAction(Qt::MoveAction);
    setIndentation(14);
  }
  Item *current() const { return tree->itemFromIndex(currentIndex()); }
  void showBranch(Item *item) {
    selectionModel()->clear();
    setRootIndex(tree->indexFromItem(item));
    setEnabled(item != nullptr);
    if (item)
      expandAll();
  }
  void selectItem(Item *item) {
    auto idx = tree->indexFromItem(item);
    setCurrentIndex(idx);
    scrollTo(idx);
  }

protected:
  void dropEvent(QDropEvent *event) override {
    auto *item = current();
    auto *target = tree->itemFromIndex(indexAt(event->position().toPoint()));
    if (event->source() != this || !item || !item->parent())
      return;
    auto *parent = target ? target : tree->itemFromIndex(rootIndex());
    if (!parent)
      return;
    int row = parent->childCount();
    if (target && target->parent() && dropIndicatorPosition() != OnItem) {
      parent = target->parent();
      row =
          parent->indexOfChild(target) + (dropIndicatorPosition() == BelowItem);
    }
    for (auto *p = parent; p; p = p->parent())
      if (p == item)
        return;
    auto *old = item->parent();
    int from = old->indexOfChild(item);
    if (old == parent && from < row)
      --row;
    bool expanded = isExpanded(currentIndex());
    {
      QSignalBlocker block(selectionModel());
      old->takeChild(from);
      parent->insertChild(row, item);
      if (parent->parent())
        expand(tree->indexFromItem(parent));
      setExpanded(tree->indexFromItem(item), expanded);
      selectItem(item);
    }
    // The item has already been moved; prevent a second removal by startDrag.
    event->setDropAction(Qt::IgnoreAction);
    event->accept();
    moved();
  }
};

// Make a restored entry current in both columns: its top-level
// ancestor in the tree, and the entry itself in the branch column
// when it is not already that ancestor.
inline void selectRestoredEntry(Tree *tree, Branch *branch, Item *item) {
  if (!tree || !item)
    return;
  Item *top = topLevelEntryAncestor(item);
  if (!top)
    return;
  if (branch)
    branch->showBranch(top);
  tree->setCurrentItem(top);
  tree->expandItem(top);
  if (branch && item != top)
    branch->selectItem(item);
  tree->scrollToItem(item);
}

class Alphabet : public QWidget {
  Tree *tree;
  const QString letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ#";
  int active = -1;
  void choose(int y) {
    int index = qBound(0, y * 27 / height(), 26);
    if (index == active)
      return;
    active = index;
    tree->jump(index == 26 ? QChar('~') : letters.at(index));
    update();
  }

public:
  explicit Alphabet(Tree *t) : tree(t) {
    setFixedWidth(fontMetrics().horizontalAdvance('W') + 12);
    setMinimumHeight(27 * 12);
    setCursor(Qt::PointingHandCursor);
  }
  void mousePressEvent(QMouseEvent *e) override { choose(e->position().y()); }
  void mouseMoveEvent(QMouseEvent *e) override { choose(e->position().y()); }
  void mouseReleaseEvent(QMouseEvent *) override {
    active = -1;
    update();
  }
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    for (int i = 0; i < 27; ++i) {
      QRectF cell(0, i * height() / 27., width(), height() / 27.);
      if (i == active)
        p.fillRect(cell, palette().highlight());
      QColor gray = palette().window().color().lightness() > 128
                        ? QColor("#999999")
                        : QColor("#858585");
      p.setPen(i == active ? palette().highlightedText().color() : gray);
      p.drawText(cell, Qt::AlignCenter, letters.mid(i, 1));
    }
  }
};
