#include "tree.h"
#include "entry_files.h"
#include "path_utils.h"
#include "preferences.h"
#include <QCryptographicHash>
#include <QtWidgets>
#include <algorithm>
#include <cstdint>

namespace {

#include "pinyin_readings.inc"

constexpr char32_t kHanFirst = 0x3400;
constexpr char32_t kHanLast = 0x9FFF;

const char *hanSyllable(char32_t cp) {
  if (cp < kHanFirst || cp > kHanLast)
    return nullptr;
  const uint16_t index = kPinyinIndex[cp - kHanFirst];
  return index == 0 ? nullptr : kPinyinSyllables[index - 1];
}

// Letters that "Latin-ASCII" folds but Unicode NFKD does not decompose.
QString latinFold(char32_t cp) {
  if (cp >= 'A' && cp <= 'Z')
    return QString(QChar(cp));
  if (cp >= 'a' && cp <= 'z')
    return QString(QChar(cp - 'a' + 'A'));
  switch (cp) {
  case 0x00C6:
  case 0x00E6:
    return QStringLiteral("AE"); // Æ æ
  case 0x0152:
  case 0x0153:
    return QStringLiteral("OE"); // Œ œ
  case 0x00D8:
  case 0x00F8:
    return QStringLiteral("O"); // Ø ø
  case 0x0141:
  case 0x0142:
    return QStringLiteral("L"); // Ł ł
  case 0x00D0:
  case 0x00F0:
  case 0x0110:
  case 0x0111:
    return QStringLiteral("D"); // Ð ð Đ đ
  case 0x00DE:
  case 0x00FE:
    return QStringLiteral("TH"); // Þ þ
  case 0x00DF:
    return QStringLiteral("SS"); // ß
  case 0x0131:
    return QStringLiteral("I"); // ı
  case 0x014A:
  case 0x014B:
    return QStringLiteral("N"); // Ŋ ŋ
  case 0x0166:
  case 0x0167:
    return QStringLiteral("T"); // Ŧ ŧ
  case 0x0126:
  case 0x0127:
    return QStringLiteral("H"); // Ħ ħ
  case 0x017F:
    return QStringLiteral("S"); // ſ
  case 0x0192:
    return QStringLiteral("F"); // ƒ
  default:
    return {};
  }
}

bool isAsciiDigit(ushort ch) { return ch >= '0' && ch <= '9'; }

// Natural ordering for the cached sort keys: digit runs compare by
// numeric value (ignoring leading zeros), all other characters compare
// by UTF-16 code unit. Returns -1, 0 or 1. Only ASCII digits are
// numeric; Han numerals such as 一/二/三 remain pinyin text.
int naturalCompare(const QString &a, const QString &b) {
  const int na = a.size();
  const int nb = b.size();
  int i = 0;
  int j = 0;
  while (i < na && j < nb) {
    const ushort ca = a.at(i).unicode();
    const ushort cb = b.at(j).unicode();
    if (isAsciiDigit(ca) && isAsciiDigit(cb)) {
      int ea = i;
      while (ea < na && isAsciiDigit(a.at(ea).unicode()))
        ++ea;
      int eb = j;
      while (eb < nb && isAsciiDigit(b.at(eb).unicode()))
        ++eb;
      int sa = i;
      while (sa < ea && a.at(sa) == QLatin1Char('0'))
        ++sa;
      int sb = j;
      while (sb < eb && b.at(sb) == QLatin1Char('0'))
        ++sb;
      const int la = ea - sa;
      const int lb = eb - sb;
      if (la != lb)
        return la < lb ? -1 : 1;
      for (int k = 0; k < la; ++k) {
        const ushort da = a.at(sa + k).unicode();
        const ushort db = b.at(sb + k).unicode();
        if (da != db)
          return da < db ? -1 : 1;
      }
      i = ea;
      j = eb;
      continue;
    }
    if (ca != cb)
      return ca < cb ? -1 : 1;
    ++i;
    ++j;
  }
  if (i < na)
    return 1;
  if (j < nb)
    return -1;
  return 0;
}

} // namespace

// Sort key: space-separated uppercase pinyin syllables for Han
// characters, folded uppercase Latin for other letters, and digit runs
// as separate numeric tokens (naturalCompare orders them by value).
// Each Han character uses its default reading; polyphonic words are
// not disambiguated (e.g. 重庆 and 重要 both use ZHONG for 重). Titles
// whose first character is neither a Han character in the table nor a
// foldable Latin letter go to the bottom bucket.
QString pronunciation(const QString &title) {
  const QString name = title.trimmed();
  // NFKD folds accented Latin letters to base + combining mark,
  // compatibility ideographs to unified Han, and fullwidth forms to
  // their ASCII equivalents before the reading lookup.
  const QList<uint> codePoints =
      name.normalized(QString::NormalizationForm_KD).toUcs4();
  if (codePoints.isEmpty())
    return QStringLiteral("~") + name.simplified().toUpper();
  const uint first = codePoints.first();
  if (!hanSyllable(first) && latinFold(first).isEmpty())
    return QStringLiteral("~") + name.simplified().toUpper();

  QStringList tokens;
  QString latin;
  QString digits;
  const auto flushLatin = [&] {
    if (!latin.isEmpty()) {
      tokens.append(latin);
      latin.clear();
    }
  };
  const auto flushDigits = [&] {
    if (!digits.isEmpty()) {
      tokens.append(digits);
      digits.clear();
    }
  };
  for (const uint cp : codePoints) {
    if (const char *syllable = hanSyllable(cp)) {
      flushLatin();
      flushDigits();
      tokens.append(QString::fromLatin1(syllable));
    } else if (cp >= '0' && cp <= '9') {
      flushLatin();
      digits.append(QChar(static_cast<char16_t>(cp)));
    } else {
      flushDigits();
      latin.append(latinFold(cp));
    }
  }
  flushLatin();
  flushDigits();
  return tokens.join(QLatin1Char(' '));
}

Entry::Entry(Item *parent, const QString &title) : Item(parent) {
    setText(0, title);
    setFlags(flags() | Qt::ItemIsEditable);
  }

void Entry::setData(int column, int role, const QVariant &value) {
    if (role == Qt::EditRole || role == Qt::DisplayRole)
      Item::setData(column, Pinyin, pronunciation(value.toString()));
    Item::setData(column, role, value);
  }

namespace {
EntryRecord entryRecordFromItem(const Item *item) {
  EntryRecord record;
  if (!item)
    return record;
  record.title = item->text(0);
  record.body = item->data(0, Body).toString();
  record.rich = item->data(0, Rich).toString();
  record.file = item->data(0, EntryFile).toString();
  record.savedTitle = item->data(0, EntryTitle).toString();
  record.link = item->data(0, EntryLink).toString();
  record.children.reserve(item->childCount());
  for (int i = 0; i < item->childCount(); ++i)
    record.children.append(entryRecordFromItem(item->child(i)));
  return record;
}

void appendRecordItems(const EntryRecord &record, Item *parent) {
  for (const EntryRecord &childRecord : record.children) {
    auto *item = new Entry(parent, childRecord.title);
    item->setData(0, Body, childRecord.body);
    item->setData(0, Rich, childRecord.rich);
    item->setData(0, EntryFile, childRecord.file);
    item->setData(0, EntryTitle, childRecord.savedTitle);
    setItemLink(item, childRecord.link);
    appendRecordItems(childRecord, item);
  }
}

void syncRecordToItem(const EntryRecord &record, Item *item) {
  item->setData(0, EntryFile, record.file);
  item->setData(0, EntryTitle, record.savedTitle);
  setItemLink(item, record.link);
  const int count = qMin(record.children.size(), item->childCount());
  for (int i = 0; i < count; ++i)
    syncRecordToItem(record.children.at(i), item->child(i));
}
} // namespace

void setItemLink(Item *item, const QString &link, bool forceOffline) {
  if (!item)
    return;
  if (item->data(0, EntryLink).toString() != link)
    item->setData(0, EntryLink, link);
  if (link.isEmpty()) {
    item->setIcon(0, QIcon());
    item->setToolTip(0, QString());
    item->setData(0, Qt::ForegroundRole, QVariant());
    return;
  }
  const QFileInfo info(link);
  const bool online =
      !forceOffline && info.exists() && info.isFile() && !info.isSymLink();
  const QIcon icon(QStringLiteral(":/icons/oxygen/document-open.png"));
  if (online) {
    item->setIcon(0, icon);
    item->setToolTip(0, link);
    item->setData(0, Qt::ForegroundRole, QVariant());
    return;
  }
  QIcon offlineIcon;
  for (const QSize &size : {QSize(16, 16), QSize(22, 22), QSize(32, 32)}) {
    const QPixmap pixmap = icon.pixmap(size, QIcon::Disabled);
    if (!pixmap.isNull())
      offlineIcon.addPixmap(pixmap);
  }
  item->setIcon(0, offlineIcon.isNull() ? icon : offlineIcon);
  item->setToolTip(0, QStringLiteral("离线（外部文件不可用）：\n%1\n右键可重新定位")
                          .arg(link));
  item->setForeground(0, QBrush(QColor(128, 128, 128)));
}

EntryRecord collectEntryRecords(const Item *rootItem) {
  EntryRecord root;
  if (!rootItem)
    return root;
  root.children.reserve(rootItem->childCount());
  for (int i = 0; i < rootItem->childCount(); ++i)
    root.children.append(entryRecordFromItem(rootItem->child(i)));
  return root;
}

void populateTreeFromRecords(const EntryRecord &root, Item *rootItem) {
  if (!rootItem)
    return;
  while (rootItem->childCount()) {
    auto *item = rootItem->takeChild(0);
    delete item;
  }
  appendRecordItems(root, rootItem);
}

void syncSavedEntryFields(const EntryRecord &root, Item *rootItem) {
  if (!rootItem)
    return;
  const int count = qMin(root.children.size(), rootItem->childCount());
  for (int i = 0; i < count; ++i)
    syncRecordToItem(root.children.at(i), rootItem->child(i));
}

bool Entry::operator<(const Item &other) const {
    const QString a = data(0, Pinyin).toString();
    const QString b = other.data(0, Pinyin).toString();
    const int cmp = naturalCompare(a, b);
    return cmp != 0 ? cmp < 0 : text(0) < other.text(0);
  }

QString validatedLastSelectedEntryFile(
    const QString &saved, const QString &dataDirectoryPath) {
  if (saved.isEmpty() || saved.contains(QChar('\\')))
    return {};
  const QString clean = QDir::cleanPath(saved);
  if (!isValidEntryRelPath(clean))
    return {};
  if (!dataDirectoryPath.isEmpty() &&
      !pathInsideDirectory(dataDirectoryPath,
                           QDir(dataDirectoryPath).filePath(clean)))
    return {};
  return clean;
}

QString lastSelectedEntryPreferenceKey(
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

Item *findEntryItemByFile(Item *item, const QString &relPath) {
  if (!item || relPath.isEmpty())
    return nullptr;
  if (QDir::cleanPath(item->data(0, EntryFile).toString()) == relPath)
    return item;
  for (int i = 0; i < item->childCount(); ++i)
    if (auto *found = findEntryItemByFile(item->child(i), relPath))
      return found;
  return nullptr;
}

Item *restoredLastSelectedEntry(Item *root,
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

bool persistLastSelectedEntryFile(bool diarySaved,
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

Item *topLevelEntryAncestor(Item *item) {
  if (!item)
    return nullptr;
  while (item->parent())
    item = item->parent();
  return item;
}

void moveEntriesToOwner(const QList<Item *> &items, Item *destination) {
  if (!destination || destination->parent())
    return;
  for (Item *item : items) {
    Item *oldParent = item ? item->parent() : nullptr;
    if (!item || !oldParent || oldParent == destination)
      continue;
    const int index = oldParent->indexOfChild(item);
    if (index < 0)
      continue;
    oldParent->takeChild(index);
    destination->addChild(item);
  }
}

bool moveEntriesToRow(Item *owner, const QList<Item *> &items, int targetRow) {
  if (!owner || items.isEmpty())
    return false;
  QList<Item *> moving;
  QList<int> indices;
  for (Item *item : items) {
    if (!item || item->parent() != owner || moving.contains(item))
      continue;
    const int index = owner->indexOfChild(item);
    if (index < 0)
      continue;
    moving.append(item);
    indices.append(index);
  }
  if (moving.isEmpty())
    return false;
  // Sort by current position so relative order is preserved.
  for (int i = 1; i < indices.size(); ++i) {
    for (int j = i; j > 0 && indices.at(j) < indices.at(j - 1); --j) {
      indices.swapItemsAt(j, j - 1);
      moving.swapItemsAt(j, j - 1);
    }
  }
  const int count = owner->childCount();
  targetRow = qBound(0, targetRow, count);
  int removedBefore = 0;
  for (int index : indices)
    if (index < targetRow)
      ++removedBefore;
  const int insertRow =
      qBound(0, targetRow - removedBefore, count - moving.size());
  QList<Item *> oldOrder;
  oldOrder.reserve(count);
  for (int i = 0; i < count; ++i)
    oldOrder.append(owner->child(i));
  QList<Item *> newOrder = oldOrder;
  for (int i = indices.size() - 1; i >= 0; --i)
    newOrder.removeAt(indices.at(i));
  for (int i = 0; i < moving.size(); ++i)
    newOrder.insert(insertRow + i, moving.at(i));
  if (newOrder == oldOrder)
    return false;
  for (int i = indices.size() - 1; i >= 0; --i)
    owner->takeChild(indices.at(i));
  for (int i = 0; i < moving.size(); ++i)
    owner->insertChild(insertRow + i, moving.at(i));
  return true;
}

void TitleDelegate::initStyleOption(QStyleOptionViewItem *option,
                       const QModelIndex &index) const {
    QStyledItemDelegate::initStyleOption(option, index);
    // First-level items are notebooks; second-level items are documents.
    // No "关于 ... ......" wrapper is shown for the notebook tree.
    if (option->text.isEmpty())
      option->text = index.parent().isValid() ? QStringLiteral("未命名")
                                              : QStringLiteral("未命名活页本");
  }

Tree::Tree() {
    setHeaderHidden(true);
    // The left column lists notebooks only; second-level documents are shown
    // by Branch. Keep items collapsed even if future code tries to expand them.
    setRootIsDecorated(false);
    setItemsExpandable(false);
    setIndentation(0);
    setItemDelegate(new TitleDelegate(this));
    setEditTriggers(DoubleClicked | EditKeyPressed);
    setExpandsOnDoubleClick(false);
    connect(itemDelegate(), &QAbstractItemDelegate::commitData, this,
            [this] { QTimer::singleShot(0, this, [this] { sortAbout(); }); });
  }

// QTreeWidget's expansion helpers are not virtual; these definitions only
// shadow the base names for statically typed Tree callers. The actual
// guarantee that the notebook column stays collapsed is
// setItemsExpandable(false) in the constructor.
void Tree::expandItem(Item *) {}
void Tree::expandAll() { collapseAll(); }
void Tree::setExpanded(const QModelIndex &, bool) {}

void Tree::sortAbout() { invisibleRootItem()->sortChildren(0, Qt::AscendingOrder); }

void Tree::jump(QChar letter) {
    for (int i = 0; i < topLevelItemCount(); ++i) {
      auto *item = topLevelItem(i);
      if (!item->data(0, Pinyin).toString().startsWith(letter))
        continue;
      setCurrentItem(item);
      scrollToItem(item, PositionAtTop);
      return;
    }
  }

Branch::Branch(Tree *owner) : tree(owner) {
    setModel(tree->model());
    setHeaderHidden(true);
    setItemDelegate(new TitleDelegate(this));
    setEditTriggers(DoubleClicked | EditKeyPressed);
    setExpandsOnDoubleClick(false);
    setSelectionMode(QAbstractItemView::ExtendedSelection);
    setDragDropMode(InternalMove);
    setDefaultDropAction(Qt::MoveAction);
    setIndentation(14);
  }

Item *Branch::current() const { return tree->itemFromIndex(currentIndex()); }

void Branch::showBranch(Item *item) {
    selectionModel()->clear();
    setRootIndex(tree->indexFromItem(item));
    setEnabled(item != nullptr);
    if (item)
      expandAll();
  }

void Branch::selectItem(Item *item) {
    auto idx = tree->indexFromItem(item);
    setCurrentIndex(idx);
    scrollTo(idx);
  }

void Branch::dropEvent(QDropEvent *event) {
    auto *owner = tree->itemFromIndex(rootIndex());
    // Documents live directly under the notebook, so dragging may only
    // reorder sibling documents. Never turn a drop on an item into a nested
    // child document.
    if (event->source() != this || !owner) {
      event->ignore();
      return;
    }
    QList<Item *> items;
    for (const QModelIndex &index : selectionModel()->selectedIndexes()) {
      Item *selected = tree->itemFromIndex(index);
      if (selected && selected->parent() == owner &&
          !items.contains(selected))
        items.append(selected);
    }
    if (items.isEmpty()) {
      Item *fallback = current();
      if (fallback && fallback->parent() == owner)
        items.append(fallback);
    }
    auto *target = tree->itemFromIndex(indexAt(event->position().toPoint()));
    if (items.isEmpty() || (target && target->parent() != owner)) {
      event->ignore();
      return;
    }
    int row = owner->childCount();
    if (target) {
      if (dropIndicatorPosition() == OnItem) {
        event->ignore();
        return;
      }
      if (items.contains(target)) {
        event->setDropAction(Qt::IgnoreAction);
        event->accept();
        return;
      }
      row = owner->indexOfChild(target) +
            (dropIndicatorPosition() == BelowItem ? 1 : 0);
    }
    std::sort(items.begin(), items.end(), [owner](Item *a, Item *b) {
      return owner->indexOfChild(a) < owner->indexOfChild(b);
    });
    QList<bool> expanded;
    for (Item *item : items)
      expanded.append(isExpanded(tree->indexFromItem(item)));
    bool changed = false;
    {
      QSignalBlocker block(selectionModel());
      changed = moveEntriesToRow(owner, items, row);
      if (changed) {
        QItemSelection selection;
        for (int i = 0; i < items.size(); ++i) {
          const QModelIndex movedIndex = tree->indexFromItem(items.at(i));
          setExpanded(movedIndex, expanded.at(i));
          selection.select(movedIndex, movedIndex);
        }
        selectionModel()->select(
            selection,
            QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        const QModelIndex currentIndex = tree->indexFromItem(items.first());
        setCurrentIndex(currentIndex);
        scrollTo(currentIndex);
      }
    }
    // The items have already been moved; prevent a second removal by startDrag.
    event->setDropAction(Qt::IgnoreAction);
    event->accept();
    if (changed && moved)
      moved();
  }

void selectRestoredEntry(Tree *tree, Branch *branch, Item *item) {
  if (!tree || !item)
    return;
  Item *top = topLevelEntryAncestor(item);
  if (!top)
    return;
  if (branch)
    branch->showBranch(top);
  tree->setCurrentItem(top);
  if (branch && item != top)
    branch->selectItem(item);
  tree->scrollToItem(item);
}

void Alphabet::choose(int y) {
    int index = qBound(0, y * 27 / height(), 26);
    if (index == active)
      return;
    active = index;
    tree->jump(index == 26 ? QChar('~') : letters.at(index));
    update();
  }

Alphabet::Alphabet(Tree *t) : tree(t) {
    setFixedWidth(fontMetrics().horizontalAdvance('W') + 12);
    setMinimumHeight(27 * 12);
    setCursor(Qt::PointingHandCursor);
  }

void Alphabet::mousePressEvent(QMouseEvent *e) { choose(e->position().y()); }

void Alphabet::mouseMoveEvent(QMouseEvent *e) { choose(e->position().y()); }

void Alphabet::mouseReleaseEvent(QMouseEvent *) {
    active = -1;
    update();
  }

void Alphabet::paintEvent(QPaintEvent *) {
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
