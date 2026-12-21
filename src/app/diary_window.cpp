#include "diary_window.h"
#include "assetrefs.h"
#include "entry_files.h"
#include "path_utils.h"
#include "preferences.h"
#include "stale_lock.h"
#include <QCollator>
#include <QDirIterator>
#include <QtWidgets>
#include <algorithm>

namespace {
bool isLinkedItem(const Item *item) {
  return item && !item->data(0, EntryLink).toString().isEmpty();
}

bool sameLinkedPath(const QString &a, const QString &b) {
  const QString ca = QDir::cleanPath(a);
  const QString cb = QDir::cleanPath(b);
#if defined(Q_OS_WIN)
  return ca.compare(cb, Qt::CaseInsensitive) == 0;
#else
  return ca == cb;
#endif
}

bool subtreeContains(Item *root, Item *target) {
  if (!root || !target)
    return false;
  if (root == target)
    return true;
  for (int i = 0; i < root->childCount(); ++i)
    if (subtreeContains(root->child(i), target))
      return true;
  return false;
}

QList<Item *> topLevelSelectedItems(const QList<Item *> &items) {
  QSet<Item *> selected;
  for (Item *item : items)
    selected.insert(item);
  QList<Item *> filtered;
  for (Item *item : items) {
    bool covered = false;
    for (Item *parent = item->parent(); parent; parent = parent->parent())
      if (selected.contains(parent)) {
        covered = true;
        break;
      }
    if (!covered)
      filtered.append(item);
  }
  return filtered;
}

void flattenDocuments(QList<EntryRecord> *documents, QList<EntryRecord> *out) {
  while (!documents->isEmpty()) {
    EntryRecord document = documents->takeFirst();
    QList<EntryRecord> children = document.children;
    document.children.clear();
    out->append(document);
    flattenDocuments(&children, out);
  }
}

// Format 2/early format 3 indexes could contain documents nested below
// documents. The current model is strictly notebook -> document, so promote
// descendants to their notebook in depth-first order without dropping data.
bool normalizeNotebookStructure(EntryRecord *root) {
  if (!root)
    return false;
  bool changed = false;
  for (EntryRecord &notebook : root->children) {
    bool nested = false;
    for (const EntryRecord &document : notebook.children)
      if (!document.children.isEmpty()) {
        nested = true;
        break;
      }
    if (!nested)
      continue;
    QList<EntryRecord> flat;
    flattenDocuments(&notebook.children, &flat);
    notebook.children = flat;
    changed = true;
  }
  return changed;
}
} // namespace

void Diary::changed() {
    dirty = true;
    timer.start(kAutosaveDelayMs);
  }

bool Diary::save(bool includeExternal) {
    timer.stop();
    // Flush debounced editor serialization first (auto-save,
    // Ctrl+S, close and data-location switch all land here); the
    // edited callback marks the diary dirty, so the flushed edit
    // is included below instead of being lost.
    text->flushPendingEdits();
    // Flushing may emit edited() -> changed() and restart the timer;
    // save() owns the write from here on.
    timer.stop();
    if (includeExternal && active && isLinkedItem(active)) {
      const auto it = externalStates.constFind(active);
      if (it != externalStates.constEnd() && it->dirty &&
          !saveExternal(active))
        return false;
    }
    if (!dirty)
      return true;
    QSignalBlocker block(tree);
    EntryRecord root = collectEntryRecords(tree->invisibleRootItem());
    QString error;
    const bool saved = store.save(&root, nullptr, &error);
    // Propagate any file/savedTitle assigned before a later failure too:
    // the old UI items kept those assignments, and a retry relies on them.
    syncSavedEntryFields(root, tree->invisibleRootItem());
    if (!saved) {
      QMessageBox::critical(this, "保存失败", error);
      return false;
    }
    dirty = false;
    return true;
  }

void Diary::updateWindowTitle() {
    if (active && isLinkedItem(active)) {
      const ExternalState state = externalStates.value(active);
      const QString title =
          active->text(0).isEmpty() ? QStringLiteral("未命名") : active->text(0);
      setWindowTitle(QStringLiteral("%1%2 - Guidance")
                         .arg(state.dirty ? QStringLiteral("*") : QString(),
                              title));
    } else {
      setWindowTitle(QStringLiteral("Guidance"));
    }
  }

void Diary::restoreSelection(Item *item) {
    if (!item)
      return;
    Item *top = topLevelEntryAncestor(item);
    if (!top)
      return;
    QSignalBlocker treeBlock(tree);
    QSignalBlocker branchBlock(branch->selectionModel());
    branch->showBranch(top);
    tree->setCurrentItem(top);
    if (item != top)
      branch->selectItem(item);
    tree->scrollToItem(item);
  }

bool Diary::confirmLeaveExternal(Item *item) {
    if (!item || !isLinkedItem(item))
      return true;
    if (active == item)
      text->flushPendingEdits();
    auto it = externalStates.find(item);
    if (it == externalStates.end() || !it->dirty)
      return true;
    QMessageBox box(QMessageBox::Warning, QStringLiteral("未保存的更改"),
                    QStringLiteral("外部文档「%1」有未保存的更改。")
                        .arg(item->text(0)),
                    QMessageBox::NoButton, this);
    QPushButton *saveButton = box.addButton(QStringLiteral("保存"),
                                            QMessageBox::AcceptRole);
    QPushButton *discardButton = box.addButton(QStringLiteral("不保存"),
                                               QMessageBox::DestructiveRole);
    box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    box.setDefaultButton(saveButton);
    box.exec();
    if (box.clickedButton() == saveButton)
      return saveExternal(item);
    if (box.clickedButton() == discardButton) {
      discardExternalEdits(item);
      return true;
    }
    return false;
  }

void Diary::discardExternalEdits(Item *item) {
    auto it = externalStates.find(item);
    if (it == externalStates.end())
      return;
    it->dirty = false;
    it->pendingText = it->doc.text;
    // Reset the live editor too: otherwise typing one more character would
    // re-dirty the discarded text and write it back on the next save.
    if (active == item && it->valid)
      text->loadExternal(it->doc.text, QFileInfo(it->doc.path).absolutePath());
    updateWindowTitle();
  }

void Diary::refreshLinkedItemMarker(Item *item) {
    if (!item || !isLinkedItem(item))
      return;
    const QString link = item->data(0, EntryLink).toString();
    const auto it = externalStates.constFind(item);
    const bool forceOffline =
        it != externalStates.constEnd() && !it->valid;
    QSignalBlocker block(tree);
    setItemLink(item, link, forceOffline);
  }

void Diary::refreshLinkedItemMarkers() {
    std::function<void(Item *)> walk = [&](Item *parent) {
      for (int i = 0; i < parent->childCount(); ++i) {
        Item *child = parent->child(i);
        refreshLinkedItemMarker(child);
        walk(child);
      }
    };
    walk(tree->invisibleRootItem());
  }

bool Diary::saveExternal(Item *item) {
    if (!item || !isLinkedItem(item))
      return true;
    if (active == item)
      text->flushPendingEdits();
    auto it = externalStates.find(item);
    if (it == externalStates.end()) {
      QMessageBox::warning(this, QStringLiteral("保存失败"),
                           QStringLiteral("外部文档当前不可用，请先重新定位文件。"));
      return false;
    }
    if (!it->dirty)
      return true;
    if (!it->valid) {
      QMessageBox box(QMessageBox::Warning,
                      QStringLiteral("外部文档不可用"),
                      QStringLiteral("外部文档当前不可用，无法保存未保存的更改。"),
                      QMessageBox::NoButton, this);
      box.setInformativeText(it->doc.path.isEmpty()
                                 ? item->data(0, EntryLink).toString()
                                 : it->doc.path);
      QPushButton *discardButton = box.addButton(
          QStringLiteral("放弃修改"), QMessageBox::DestructiveRole);
      QPushButton *cancelButton =
          box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
      box.setDefaultButton(cancelButton);
      box.exec();
      if (box.clickedButton() == discardButton) {
        discardExternalEdits(item);
        return true;
      }
      return false;
    }
    if (it->pendingText == it->doc.text) {
      it->dirty = false;
      updateWindowTitle();
      return true;
    }
    bool missing = false;
    LinkedWritePolicy writePolicy = LinkedWritePolicy::RequireUnchanged;
    QString error;
    const bool unchanged = linkedDocumentMatchesDisk(it->doc, &missing, &error);
    if (!unchanged) {
      if (!error.isEmpty()) {
        QMessageBox box(QMessageBox::Critical, QStringLiteral("保存失败"),
                        QStringLiteral("无法保存外部文档。"), QMessageBox::NoButton,
                        this);
        box.setInformativeText(error);
        QPushButton *discardButton = box.addButton(
            QStringLiteral("放弃修改"), QMessageBox::DestructiveRole);
        QPushButton *cancelButton =
            box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
        box.setDefaultButton(cancelButton);
        box.exec();
        if (box.clickedButton() == discardButton) {
          discardExternalEdits(item);
          return true;
        }
        return false;
      }
      if (missing) {
        QMessageBox box(QMessageBox::Warning,
                        QStringLiteral("外部文件缺失"),
                        QStringLiteral("外部文件已不存在："), QMessageBox::NoButton,
                        this);
        box.setInformativeText(it->doc.path);
        QPushButton *recreateButton = box.addButton(
            QStringLiteral("重新创建"), QMessageBox::AcceptRole);
        QPushButton *discardButton = box.addButton(
            QStringLiteral("放弃修改"), QMessageBox::DestructiveRole);
        QPushButton *cancelButton =
            box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
        box.setDefaultButton(cancelButton);
        box.exec();
        if (box.clickedButton() == discardButton) {
          discardExternalEdits(item);
          return true;
        }
        if (box.clickedButton() != recreateButton)
          return false;
        writePolicy = LinkedWritePolicy::AllowCreate;
      } else {
        QMessageBox box(this);
        box.setIcon(QMessageBox::Warning);
        box.setWindowTitle(QStringLiteral("文件已被修改"));
        box.setText(QStringLiteral("外部文件已在其他程序中修改："));
        box.setInformativeText(it->doc.path);
        QPushButton *overwrite = box.addButton(QStringLiteral("覆盖文件"),
                                                QMessageBox::AcceptRole);
        QPushButton *reload = box.addButton(QStringLiteral("重新加载"),
                                             QMessageBox::DestructiveRole);
        QPushButton *cancel = box.addButton(QStringLiteral("取消"),
                                             QMessageBox::RejectRole);
        box.setDefaultButton(cancel);
        box.exec();
        if (!box.clickedButton() || box.clickedButton() == cancel)
          return false;
        if (box.clickedButton() == reload) {
          LinkedDocument fresh;
          if (!readLinkedDocument(it->doc.path, &fresh, &error)) {
            QMessageBox::critical(this, QStringLiteral("重新加载失败"), error);
            return false;
          }
          it->doc = fresh;
          it->pendingText = fresh.text;
          it->dirty = false;
          if (active == item)
            text->loadExternal(fresh.text,
                               QFileInfo(fresh.path).absolutePath());
          updateWindowTitle();
          return true;
        }
        if (box.clickedButton() == overwrite)
          writePolicy = LinkedWritePolicy::Overwrite;
      }
    }
    if (!writeLinkedDocument(&it->doc, it->pendingText, it->doc.hash, &error,
                             writePolicy)) {
      QMessageBox::critical(this, QStringLiteral("保存失败"), error);
      return false;
    }
    it->pendingText = it->doc.text;
    it->dirty = false;
    updateWindowTitle();
    return true;
  }

void Diary::loadLinkedItem(Item *item) {
    const QString path = item->data(0, EntryLink).toString();
    LinkedDocument doc;
    QString error;
    ExternalState state;
    if (!readLinkedDocument(path, &doc, &error)) {
      {
        QSignalBlocker block(tree);
        setItemLink(item, path, true);
      }
      state.valid = false;
      externalStates.insert(item, state);
      text->setEnabled(false);
      text->loadExternal(QString(), QFileInfo(path).absolutePath());
      QMessageBox::warning(this, QStringLiteral("无法打开外部文档"), error);
      updateWindowTitle();
      return;
    }
    {
      QSignalBlocker block(tree);
      setItemLink(item, path);
    }
    state.valid = true;
    state.doc = doc;
    state.pendingText = doc.text;
    state.dirty = false;
    externalStates.insert(item, state);
    text->setEnabled(true);
    text->loadExternal(doc.text, QFileInfo(doc.path).absolutePath());
    updateWindowTitle();
  }

void Diary::select(Item *item) {
    if (active && active == item) {
      if (item && isLinkedItem(item)) {
        const auto it = externalStates.constFind(item);
        if (it == externalStates.constEnd() || !it->valid)
          loadLinkedItem(item);
        else
          refreshLinkedItemMarker(item);
      }
      return;
    }
    // Deliver the outgoing entry's pending edits to it before
    // active (and thus the edited callback's target) changes.
    text->flushPendingEdits();
    if (active && isLinkedItem(active)) {
      const auto it = externalStates.constFind(active);
      if (it != externalStates.constEnd() && it->dirty &&
          !confirmLeaveExternal(active)) {
        restoreSelection(active);
        return;
      }
      // A clean external document does not need to keep its full text in
      // memory while another entry is active; selecting it again reloads it.
      const auto old = externalStates.find(active);
      if (old != externalStates.end() && !old->dirty)
        externalStates.remove(active);
    }
    active = item;
    if (!item) {
      text->setEnabled(false);
      text->load(QString(), QString());
      updateWindowTitle();
      return;
    }
    if (isLinkedItem(item)) {
      loadLinkedItem(item);
      return;
    }
    text->setEnabled(true);
    text->load(item->data(0, Body).toString(),
               item->data(0, Rich).toString());
    updateWindowTitle();
  }

void Diary::add(Item *parent) {
    // Documents only live directly under a notebook; never create a third level.
    if (parent && parent->parent())
      return;
    auto *item = new Entry(parent ? parent : tree->invisibleRootItem(), "");
    if (parent) {
      tree->scrollToItem(item);
      branch->selectItem(item);
      branch->setFocus();
      branch->edit(branch->currentIndex());
    } else {
      tree->setCurrentItem(item);
      tree->scrollToItem(item);
      tree->setFocus();
      tree->editItem(item);
    }
    changed();
  }

void Diary::clearExternalStates(Item *item) {
    if (!item)
      return;
    externalStates.remove(item);
    for (int i = 0; i < item->childCount(); ++i)
      clearExternalStates(item->child(i));
  }

void Diary::remove(Item *item) {
    if (!item)
      return;
    if (!item->parent()) {
      removeTopLevelNotebook(item);
      return;
    }
    removeDocument(item);
  }

void Diary::removeTopLevelNotebook(Item *item) {
    if (!item || item->parent())
      return;
    text->flushPendingEdits();
    if (active && subtreeContains(item, active) && isLinkedItem(active)) {
      const auto state = externalStates.constFind(active);
      if (state != externalStates.constEnd() && state->dirty &&
          !confirmLeaveExternal(active))
        return;
    }
    int internalCount = 0, linkedCount = 0;
    std::function<void(Item *)> count = [&](Item *parent) {
      for (int i = 0; i < parent->childCount(); ++i) {
        Item *child = parent->child(i);
        if (isLinkedItem(child))
          ++linkedCount;
        else
          ++internalCount;
        count(child);
      }
    };
    count(item);
    const QString title =
        item->text(0).isEmpty() ? QStringLiteral("未命名活页本") : item->text(0);
    const QString question =
        QStringLiteral("删除活页本「%1」？\n其中 %2 个内部文档将被删除，%3 个"
                       "外部挂载将解除挂载。\n外部文件不会被删除。")
            .arg(title)
            .arg(internalCount)
            .arg(linkedCount);
    if (QMessageBox::question(this, QStringLiteral("删除活页本"), question,
                              QMessageBox::Yes | QMessageBox::No,
                              QMessageBox::No) != QMessageBox::Yes)
      return;
    const int index = tree->indexOfTopLevelItem(item);
    const bool activeInSubtree = active && subtreeContains(item, active);
    if (activeInSubtree)
      active = nullptr;
    {
      QSignalBlocker treeBlock(tree);
      QSignalBlocker branchBlock(branch->selectionModel());
      clearExternalStates(item);
      branch->setRootIndex(QModelIndex());
      delete item;
      tree->sortAbout();
    }
    if (tree->topLevelItemCount() > 0) {
      Item *next =
          tree->topLevelItem(qBound(0, index, tree->topLevelItemCount() - 1));
      selectRestoredEntry(tree, branch, next);
      select(next);
    } else {
      branch->showBranch(nullptr);
      select(nullptr);
    }
    changed();
    updateWindowTitle();
  }

void Diary::removeDocument(Item *item) {
    if (!item || !item->parent())
      return;
    text->flushPendingEdits();
    const bool linked = isLinkedItem(item);
    const bool wasActive = (active == item);
    if (linked && wasActive) {
      const auto state = externalStates.constFind(item);
      if (state != externalStates.constEnd() && state->dirty &&
          !confirmLeaveExternal(item))
        return;
    }
    const QString title =
        item->text(0).isEmpty() ? QStringLiteral("未命名") : item->text(0);
    const QString heading =
        linked ? QStringLiteral("解除挂载") : QStringLiteral("删除文档");
    const QString question =
        linked ? QStringLiteral("解除挂载「%1」？\n外部文件不会被删除。").arg(title)
               : QStringLiteral("删除当前文档？");
    if (QMessageBox::question(this, heading, question,
                              QMessageBox::Yes | QMessageBox::No,
                              QMessageBox::No) != QMessageBox::Yes)
      return;
    Item *parent = item->parent();
    const int index = parent->indexOfChild(item);
    // Documents are leaves in the current model. Keep any child records from a
    // hand-edited/legacy index as siblings instead of deleting them.
    QList<Item *> children = item->takeChildren();
    if (wasActive)
      active = nullptr;
    {
      QSignalBlocker treeBlock(tree);
      QSignalBlocker branchBlock(branch->selectionModel());
      externalStates.remove(item);
      delete item;
      if (!children.isEmpty())
        parent->insertChildren(index, children);
    }
    changed();
    if (wasActive) {
      Item *next = parent->childCount() > 0
                       ? parent->child(qBound(0, index, parent->childCount() - 1))
                       : nullptr;
      if (next)
        branch->selectItem(next);
      else
        select(parent);
    }
    updateWindowTitle();
  }

QList<Item *> Diary::selectedBranchEntries() const {
    QList<Item *> result;
    Item *owner = tree->itemFromIndex(branch->rootIndex());
    if (!owner)
      return result;
    std::function<void(Item *)> walk = [&](Item *parent) {
      for (int i = 0; i < parent->childCount(); ++i) {
        Item *child = parent->child(i);
        const QModelIndex index = tree->indexFromItem(child);
        if (index.isValid() && branch->selectionModel()->isSelected(index))
          result.append(child);
        walk(child);
      }
    };
    walk(owner);
    return result;
  }

void Diary::removeSelectedEntries() {
    QList<Item *> items = topLevelSelectedItems(selectedBranchEntries());
    if (items.isEmpty())
      return;
    text->flushPendingEdits();
    const bool activeDeleted = active && items.contains(active);
    int linkedCount = 0, internalCount = 0;
    for (Item *item : items) {
      if (isLinkedItem(item))
        ++linkedCount;
      else
        ++internalCount;
    }
    if (activeDeleted && isLinkedItem(active)) {
      const auto state = externalStates.constFind(active);
      if (state != externalStates.constEnd() && state->dirty &&
          !confirmLeaveExternal(active))
        return;
    }
    QString question;
    if (internalCount == 0)
      question = QStringLiteral("解除挂载 %1 个文档？\n不会删除外部文件。")
                     .arg(linkedCount);
    else if (linkedCount == 0)
      question = QStringLiteral("删除 %1 个文档？").arg(internalCount);
    else
      question = QStringLiteral("删除 %1 个文档（其中 %2 个外部挂载仅解除挂载）？"
                                "\n不会删除外部文件。")
                     .arg(items.size())
                     .arg(linkedCount);
    if (QMessageBox::question(this, QStringLiteral("删除/解除挂载"), question,
                              QMessageBox::Yes | QMessageBox::No,
                              QMessageBox::No) != QMessageBox::Yes)
      return;
    Item *owner = tree->itemFromIndex(branch->rootIndex());
    struct Snapshot {
      Item *item;
      int depth;
      int index;
    };
    QList<Snapshot> snapshots;
    for (Item *item : items) {
      int depth = 0;
      for (Item *p = item->parent(); p; p = p->parent())
        ++depth;
      Item *parent = item->parent();
      if (!parent)
        continue;
      snapshots.append({item, depth, parent->indexOfChild(item)});
    }
    std::sort(snapshots.begin(), snapshots.end(),
              [](const Snapshot &a, const Snapshot &b) {
                if (a.depth != b.depth)
                  return a.depth > b.depth;
                return a.index > b.index;
              });
    if (activeDeleted)
      active = nullptr;
    {
      QSignalBlocker treeBlock(tree);
      QSignalBlocker branchBlock(branch->selectionModel());
      for (const Snapshot &snapshot : snapshots) {
        Item *item = snapshot.item;
        Item *parent = item->parent();
        if (!parent)
          continue;
        const int index = parent->indexOfChild(item);
        if (index < 0)
          continue;
        // Only the selected item is removed. Its state is no longer needed,
        // while any surviving child items keep working and retain their own
        // external states.
        auto children = item->takeChildren();
        externalStates.remove(item);
        delete item;
        if (!children.isEmpty())
          parent->insertChildren(index, children);
      }
      branch->selectionModel()->clear();
      if (activeDeleted) {
        const QModelIndex root = branch->rootIndex();
        if (root.isValid())
          branch->setRootIndex(root);
      }
    }
    changed();
    if (activeDeleted) {
      Item *next = nullptr;
      if (owner && owner->childCount() > 0)
        next = owner->child(0);
      if (!next)
        next = owner;
      if (next) {
        selectRestoredEntry(tree, branch, next);
        select(next);
      } else {
        select(nullptr);
      }
    } else if (active) {
      restoreSelection(active);
    }
    updateWindowTitle();
  }

bool Diary::chooseMoveDestination(Item **destination) {
    if (!destination)
      return false;
    Item *sourceOwner = tree->itemFromIndex(branch->rootIndex());
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("移动到活页本"));
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(QStringLiteral("将选中的文档移动到："), &dialog));
    auto *list = new QListWidget(&dialog);
    layout->addWidget(list, 1);
    QList<Item *> targets;
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
      Item *item = tree->topLevelItem(i);
      if (item == sourceOwner)
        continue;
      const QString title = item->text(0).isEmpty()
                                ? QStringLiteral("未命名活页本")
                                : item->text(0);
      list->addItem(title);
      targets.append(item);
    }
    if (targets.isEmpty()) {
      QMessageBox::information(this, QStringLiteral("移动到活页本"),
                               QStringLiteral("没有其他活页本，请先新建活页本。"));
      return false;
    }
    list->setCurrentRow(0);
    connect(list, &QListWidget::itemDoubleClicked, &dialog,
            [&](QListWidgetItem *) { dialog.accept(); });
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok |
                                         QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(360, 300);
    if (dialog.exec() != QDialog::Accepted || list->currentRow() < 0 ||
        list->currentRow() >= targets.size())
      return false;
    *destination = targets.at(list->currentRow());
    return true;
  }

void Diary::moveSelectedEntries() {
    QList<Item *> items = topLevelSelectedItems(selectedBranchEntries());
    if (items.isEmpty())
      return;
    text->flushPendingEdits();
    Item *destination = nullptr;
    if (!chooseMoveDestination(&destination) || !destination)
      return;
    moveEntriesToOwner(items, destination);
    changed();
    if (active)
      restoreSelection(active);
    else if (tree->topLevelItemCount() > 0)
      restoreSelection(tree->topLevelItem(0));
  }

void Diary::mountExternalPaths(Item *notebook,
                               const QStringList &paths) {
    if (!notebook || notebook->parent())
      return;
    QStringList errors;
    QList<Item *> mounted;
    for (const QString &path : paths) {
      QString error;
      const QString link = normalizedExternalMarkdownPath(path, &error);
      if (link.isEmpty()) {
        errors.append(QStringLiteral("%1\n%2").arg(path, error));
        continue;
      }
      Item *existing = nullptr;
      for (int i = 0; i < notebook->childCount(); ++i) {
        Item *child = notebook->child(i);
        if (isLinkedItem(child) &&
            sameLinkedPath(child->data(0, EntryLink).toString(), link)) {
          existing = child;
          break;
        }
      }
      if (existing) {
        mounted.append(existing);
        continue;
      }
      const QFileInfo info(link);
      const QString folder = info.dir().dirName();
      const QString base = folder.isEmpty()
                               ? info.fileName()
                               : folder + QStringLiteral("-") + info.fileName();
      QSet<QString> siblingTitles;
      for (int i = 0; i < notebook->childCount(); ++i)
        siblingTitles.insert(notebook->child(i)->text(0));
      QString title = base;
      for (int n = 2; siblingTitles.contains(title); ++n)
        title = base + QStringLiteral(" (%1)").arg(n);
      auto *item = new Entry(notebook, title);
      setItemLink(item, link);
      mounted.append(item);
    }
    if (!mounted.isEmpty()) {
      changed();
      const bool activeDirtyExternal =
          active && isLinkedItem(active) &&
          externalStates.value(active).dirty;
      if (!activeDirtyExternal) {
        selectRestoredEntry(tree, branch, mounted.first());
        select(mounted.first());
      }
    }
    if (!errors.isEmpty())
      QMessageBox::warning(this, QStringLiteral("部分文件未挂载"),
                           errors.join(QStringLiteral("\n\n")));
  }

void Diary::mountExternalFiles(Item *target) {
    Item *notebook = target ? (target->parent() ? topLevelEntryAncestor(target)
                                                 : target)
                            : (tree->currentItem()
                                   ? topLevelEntryAncestor(tree->currentItem())
                                   : nullptr);
    if (!notebook || notebook->parent()) {
      QMessageBox::information(this, QStringLiteral("挂载本地 Markdown"),
                               QStringLiteral("请先选择或新建一个活页本。"));
      return;
    }
    const QString start =
        lastMountDir.isEmpty() ? QDir::homePath() : lastMountDir;
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("挂载本地 Markdown"), start,
        QStringLiteral("Markdown 文档 (*.md *.markdown)"));
    if (files.isEmpty())
      return;
    lastMountDir = QFileInfo(files.first()).absolutePath();
    mountExternalPaths(notebook, files);
  }

void Diary::mountExternalFolder(Item *target) {
    Item *notebook = target ? (target->parent() ? topLevelEntryAncestor(target)
                                                 : target)
                            : (tree->currentItem()
                                   ? topLevelEntryAncestor(tree->currentItem())
                                   : nullptr);
    if (!notebook || notebook->parent()) {
      QMessageBox::information(this, QStringLiteral("挂载文件夹中的 Markdown"),
                               QStringLiteral("请先选择或新建一个活页本。"));
      return;
    }
    const QString start =
        lastMountDir.isEmpty() ? QDir::homePath() : lastMountDir;
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("挂载文件夹中的 Markdown"), start);
    if (dir.isEmpty())
      return;
    lastMountDir = dir;
    QStringList files;
    QDirIterator it(dir, {QStringLiteral("*.md"), QStringLiteral("*.markdown")},
                    QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
      it.next();
      if (it.fileInfo().isSymLink())
        continue;
      files.append(it.fileInfo().absoluteFilePath());
      if (files.size() >= 500) {
        QMessageBox::information(
            this, QStringLiteral("挂载文件夹中的 Markdown"),
            QStringLiteral("一个文件夹最多一次挂载 500 个 Markdown 文件，"
                           "其余文件已忽略。"));
        break;
      }
    }
    if (files.isEmpty()) {
      QMessageBox::information(this, QStringLiteral("挂载文件夹中的 Markdown"),
                               QStringLiteral("该文件夹中没有 Markdown 文件。"));
      return;
    }
    QCollator collator;
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    std::sort(files.begin(), files.end(), [&collator](const QString &a,
                                                      const QString &b) {
      return collator.compare(a, b) < 0;
    });
    mountExternalPaths(notebook, files);
  }

void Diary::relocateExternal(Item *item) {
    if (!item || !isLinkedItem(item))
      return;
    // Deliver any debounced source edit before checking/replacing the
    // external state, so a stale pending flush cannot mark the reloaded
    // document dirty with the previous text.
    text->flushPendingEdits();
    if (active == item) {
      const auto state = externalStates.constFind(item);
      if (state != externalStates.constEnd() && state->dirty &&
          !confirmLeaveExternal(item))
        return;
    }
    const QString oldPath = item->data(0, EntryLink).toString();
    const QString start = lastMountDir.isEmpty()
                              ? QFileInfo(oldPath).absolutePath()
                              : lastMountDir;
    const QString file = QFileDialog::getOpenFileName(
        this, QStringLiteral("重新定位外部文档"), start,
        QStringLiteral("Markdown 文档 (*.md *.markdown)"));
    if (file.isEmpty())
      return;
    lastMountDir = QFileInfo(file).absolutePath();
    QString error;
    const QString link = normalizedExternalMarkdownPath(file, &error);
    if (link.isEmpty()) {
      QMessageBox::warning(this, QStringLiteral("无法挂载"), error);
      return;
    }
    setItemLink(item, link);
    externalStates.remove(item);
    changed();
    if (active == item)
      loadLinkedItem(item);
    updateWindowTitle();
  }

void Diary::reloadExternal(Item *item) {
    if (!item || !isLinkedItem(item))
      return;
    // Flush the 120 ms source debounce first: otherwise the pending edit
    // would be delivered by loadExternal() after the freshly reloaded state
    // was installed, marking that new state dirty with the old text.
    text->flushPendingEdits();
    if (active == item) {
      const auto state = externalStates.constFind(item);
      if (state != externalStates.constEnd() && state->dirty &&
          !confirmLeaveExternal(item))
        return;
      loadLinkedItem(item);
    } else {
      externalStates.remove(item);
      QSignalBlocker block(tree);
      setItemLink(item, item->data(0, EntryLink).toString());
    }
    updateWindowTitle();
  }

void Diary::layoutDefaultToolbars() {
    auto bars = text->toolbars();
    auto context = text->contextToolbars();
    for (auto *bar : bars) {
      bar->setMovable(true);
      bar->setFloatable(true);
    }
    if (bars.size() >= 4) {
      addToolBar(Qt::TopToolBarArea, bars[0]);
      addToolBar(Qt::TopToolBarArea, bars[1]);
      addToolBar(Qt::TopToolBarArea, bars[2]);
      addToolBarBreak(Qt::TopToolBarArea);
      addToolBar(Qt::TopToolBarArea, bars[3]);
      for (int i = 4; i < bars.size(); ++i)
        addToolBar(Qt::TopToolBarArea, bars[i]);
    } else {
      for (auto *bar : bars)
        addToolBar(Qt::TopToolBarArea, bar);
    }
    for (auto *bar : bars)
      bar->setVisible(!context.contains(bar));
  }

void Diary::saveLayoutState() {
    preferences().setValue(PreferenceKey::kToolbars, QMainWindow::saveState());
    preferences().setValue(PreferenceKey::kColumns, split->saveState());
    preferences().sync();
  }

void Diary::resetDefaultLayout() {
    auto bars = text->toolbars();
    for (auto *bar : bars) {
      removeToolBar(bar);
      bar->hide();
    }
    layoutDefaultToolbars();
    const int totalWidth = qMax(640, split->width());
    split->setSizes({180, 160, qMax(300, totalWidth - 340)});
    text->resetLayoutState();
    text->syncToolbarChecks();
    text->refreshContext();
    text->matchMenuBarStyle();
    saveLayoutState();
  }

bool Diary::eventFilter(QObject *watched, QEvent *event) {
    if (event->type() == QEvent::MouseButtonRelease) {
      if (auto *widget = qobject_cast<QWidget *>(watched)) {
        for (QWidget *p = widget; p && p != this; p = p->parentWidget()) {
          if (qobject_cast<QToolBar *>(p)) {
            if (isVisible())
              layoutTimer.start(kLayoutSaveDelayAfterReleaseMs);
            break;
          }
        }
      }
    }
    return QMainWindow::eventFilter(watched, event);
  }

void Diary::changeEvent(QEvent *event) {
  QMainWindow::changeEvent(event);
  if (event->type() == QEvent::ActivationChange && isActiveWindow())
    refreshLinkedItemMarkers();
}

void Diary::showEvent(QShowEvent *event) {
    QMainWindow::showEvent(event);
    text->matchMenuBarStyle();
  }

bool Diary::switchDataLocation(const QString &key) {
    const QString target = dataDirForLocationKey(key);
    if (!save())
      return false;
    preferences().setValue(PreferenceKey::kDataLocation, key);
    preferences().sync();
    QMessageBox::information(
        this, "数据保存位置",
        QString("数据位置已设置为：\n%1\n原目录的数据不会移动或复制。\n重新启动 Guidance 后生效。")
            .arg(target));
    return true;
  }

bool Diary::collectItemAssetRefs(Item *item, QSet<QString> &refs,
                                   QStringList &sources) {
    bool complete = collectAssetRefsFromRich(item->data(0, Rich).toString(),
                                             refs, &sources);
    collectAssetRefsFromText(item->data(0, Body).toString(), refs, &sources);
    for (int i = 0; i < item->childCount(); ++i)
      complete =
          collectItemAssetRefs(item->child(i), refs, sources) && complete;
    return complete;
  }

void Diary::cleanupUnusedAssets() {
    QSet<QString> referenced;
    QStringList sources;
    bool complete = true;
    for (int i = 0; i < tree->topLevelItemCount(); ++i)
      complete = collectItemAssetRefs(tree->topLevelItem(i), referenced,
                                      sources) &&
                 complete;
    // Skipped entirely when any entry that should be scanned could
    // not be (assetrefs.h), so untracked entries' assets survive.
    // Tracked (loaded/written) entry files are skipped in the
    // on-disk scan: their references were collected from memory
    // above. That is safe only because cleanup runs after a
    // successful save (closeEvent returns without cleaning up when
    // save fails), when memory and disk agree; untracked files are
    // still scanned and a bad one still skips cleanup entirely.
    removeUnreferencedAssets(store.directory(), referenced, complete,
                             sources, store.trackedEntryFiles());
  }

void Diary::closeEvent(QCloseEvent *event) {
    tree->setFocus(); // Commit an in-progress rename before writing.
    preferences().setValue(PreferenceKey::kWindow, saveGeometry());
    saveLayoutState();
    if (!save()) {
      event->ignore();
      return;
    }
    // Only a successfully saved diary may record its selection, so
    // the restored entry on the next start is one that reached disk.
    persistLastSelectedEntryFile(
        true, active ? active->data(0, EntryFile).toString() : QString(),
        store.directory());
    // Images whose reference count has dropped to zero are kept for the
    // session so Ctrl+Z still works; finally release them on close.
    cleanupUnusedAssets();
  }

Diary::Diary(const QString &dir)
      : store(dir), lock(dir + "/diary.lock") {
    setWindowTitle("Guidance");
    resize(1150, 680);
    setMenuBar(text->takeMenuBar());
    text->setupResetLayout([this] { resetDefaultLayout(); });
    text->setupDataLocation(
        [this](const QString &key) { return switchDataLocation(key); });
    layoutDefaultToolbars();
    setCentralWidget(split);
    auto *left = new QWidget;
    auto *row = new QHBoxLayout(left);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(0);
    row->addWidget(new Alphabet(tree));
    row->addWidget(tree);
    auto column = [this](QWidget *content) {
      auto *panel = new QWidget;
      auto *layout = new QVBoxLayout(panel);
      layout->setContentsMargins(0, 0, 0, 0);
      layout->setSpacing(0);
      auto *bar = new QToolBar;
      bar->setIconSize({16, 16});
      bar->setFixedHeight(43);
      bar->setStyleSheet(
          "QToolBar {border:none; padding: 0 3px; spacing:2px;}");
      layout->addWidget(bar);
      layout->addWidget(content, 1);
      split->addWidget(panel);
      return bar;
    };
    auto *rootBar = column(left);
    auto *childBar = column(branch);
    split->addWidget(text);
    split->setSizes({180, 160, 810});
    split->setStretchFactor(2, 1);
    split->setChildrenCollapsible(false);
    restoreGeometry(preferences().value(PreferenceKey::kWindow).toByteArray());
    QMainWindow::restoreState(preferences().value(PreferenceKey::kToolbars).toByteArray());
    split->restoreState(preferences().value(PreferenceKey::kColumns).toByteArray());
    const auto restoredSizes = split->sizes();
    if (restoredSizes.size() == 3 && qAbs(restoredSizes[0] - 225) <= 8 &&
        qAbs(restoredSizes[1] - 200) <= 8) {
      split->setSizes({180, 160,
                       qMax(290, restoredSizes[0] + restoredSizes[1] +
                                     restoredSizes[2] - 340)});
    }
    text->syncToolbarChecks();
    text->refreshContext();
    layoutTimer.setSingleShot(true);
    connect(&layoutTimer, &QTimer::timeout, this, [this] { saveLayoutState(); });
    for (auto *bar : text->toolbars()) {
      connect(bar, &QToolBar::topLevelChanged, this, [this] {
        if (isVisible())
          layoutTimer.start(kLayoutSaveDelayMs);
      });
      connect(bar, &QToolBar::orientationChanged, this, [this] {
        if (isVisible())
          layoutTimer.start(kLayoutSaveDelayMs);
      });
      connect(bar, &QToolBar::visibilityChanged, this, [this] {
        if (isVisible())
          layoutTimer.start(kLayoutSaveDelayMs);
      });
    }
    qApp->installEventFilter(this);
    branch->moved = [this] {
      select(branch->current());
      changed();
    };
    timer.setSingleShot(true);
    // Debounced auto-save only writes the internal diary; mounted external
    // files are written explicitly through Ctrl+S / save and leave prompts.
    connect(&timer, &QTimer::timeout, this, [this] { save(false); });
    connect(tree, &Tree::currentItemChanged, this, [this](Item *item) {
      QSignalBlocker block(branch->selectionModel());
      branch->showBranch(item);
      select(item);
    });
    connect(tree, &Tree::itemClicked, this, [this](Item *item) {
      branch->selectionModel()->clear();
      select(item);
    });
    connect(branch->selectionModel(), &QItemSelectionModel::currentChanged,
            this, [this](const QModelIndex &index) {
              select(index.isValid() ? tree->itemFromIndex(index)
                                     : tree->currentItem());
            });
    connect(branch, &QTreeView::clicked, this, [this](const QModelIndex &index) {
      Item *item = tree->itemFromIndex(index);
      if (item && item == active && isLinkedItem(item))
        select(item);
    });
    connect(tree, &Tree::itemChanged, this, [this] {
      changed();
      if (active)
        updateWindowTitle();
    });
    text->edited = [this](const QString &body, const QString &rich) {
      if (active) {
        active->setData(0, Body, body);
        active->setData(0, Rich, rich);
        // Explicit, not just via the tree's itemChanged: a flush
        // from save() runs before the tree blocker, and from
        // select() while active is about to change -- both must
        // leave the diary marked dirty for the flushed content.
        changed();
      }
    };
    text->externalEdited = [this](const QString &body) {
      if (!active || !isLinkedItem(active))
        return;
      auto it = externalStates.find(active);
      if (it == externalStates.end() || !it->valid)
        return;
      if (it->dirty && it->pendingText == body)
        return;
      it->pendingText = body;
      it->dirty = (body != it->doc.text);
      updateWindowTitle();
    };
    auto *root = addAction("活页本", QKeySequence::New, this,
                           [this] { add(nullptr); });
    root->setToolTip("新建活页本");
    text->setupFileActions([this] { add(nullptr); }, [this] { save(); });
    auto *child =
        addAction("文档", QKeySequence("Ctrl+Alt+N"), this, [this] {
          if (tree->currentItem())
            add(tree->currentItem());
        });
    child->setToolTip("新建文档");
    auto *mountFiles =
        addAction("挂载本地 Markdown…", this,
                  [this] { mountExternalFiles(tree->currentItem()); });
    mountFiles->setIcon(QIcon(":/icons/oxygen/document-open.png"));
    mountFiles->setToolTip("挂载本地 Markdown（原地读写，不复制文件）");
    auto *mountFolder =
        addAction("挂载文件夹中的 Markdown…", this,
                  [this] { mountExternalFolder(tree->currentItem()); });
    root->setIcon(text->icon("M4 12h16M12 4v16"));
    child->setIcon(root->icon());
    auto refresh = [this, child] {
      child->setEnabled(tree->currentItem());
    };
    connect(tree, &Tree::currentItemChanged, this, refresh);
    refresh();
    addAction("保存", QKeySequence::Save, this, [this] { save(); });
    for (QTreeView *view : QList<QTreeView *>{tree, branch}) {
      auto *bar = view == tree ? rootBar : childBar;
      auto *createAction = view == tree ? root : child;
      bar->addAction(createAction);
      auto *button =
          qobject_cast<QToolButton *>(bar->widgetForAction(createAction));
      button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
      if (view == tree) {
        bar->addAction(mountFiles);
        if (auto *b = qobject_cast<QToolButton *>(
                bar->widgetForAction(mountFiles)))
          b->setToolButtonStyle(Qt::ToolButtonIconOnly);
      }
      auto *rename =
          bar->addAction(text->icon("M4 16L16 4l4 4L8 20l-5 1zM13 7l4 4"),
                         "重命名", view, [view] {
                           view->setFocus();
                           view->edit(view->currentIndex());
                         });
      auto *del =
          view->addAction("删除文档", QKeySequence::Delete, this, [this, view] {
            if (view == branch)
              removeSelectedEntries();
            else
              remove(tree->itemFromIndex(view->currentIndex()));
          });
      del->setShortcutContext(Qt::WidgetShortcut);
      del->setIcon(
          text->icon("M3 6h18M9 6V3h6v3M6 6l1 15h10l1-15M10 10v7M14 10v7"));
      bar->addAction(del);
      auto updateButtons = [this, view, rename, del] {
        const bool hasCurrent = view->currentIndex().isValid();
        const bool hasSelection = view->selectionModel()->hasSelection() ||
                                  hasCurrent;
        rename->setEnabled(hasCurrent);
        del->setEnabled(hasSelection);
        if (view == branch) {
          const QList<Item *> selected = selectedBranchEntries();
          bool allLinked = !selected.isEmpty();
          for (Item *item : selected)
            if (!isLinkedItem(item)) {
              allLinked = false;
              break;
            }
          del->setText(allLinked ? QStringLiteral("解除挂载")
                                 : QStringLiteral("删除文档"));
        } else {
          Item *current = tree->itemFromIndex(view->currentIndex());
          del->setText(current && !current->parent()
                           ? QStringLiteral("删除活页本")
                           : QStringLiteral("删除文档"));
        }
      };
      connect(view->selectionModel(), &QItemSelectionModel::currentChanged,
              this, updateButtons);
      connect(view->selectionModel(),
              &QItemSelectionModel::selectionChanged, this, updateButtons);
      connect(tree, &Tree::currentItemChanged, this, updateButtons);
      updateButtons();
      view->setContextMenuPolicy(Qt::CustomContextMenu);
      connect(view, &QTreeView::customContextMenuRequested, this,
              [this, view, root, child, rename, del, mountFiles,
               mountFolder](QPoint p) {
                auto idx = view->indexAt(p);
                QMenu menu;
                if (idx.isValid() &&
                    !view->selectionModel()->isSelected(idx))
                  view->setCurrentIndex(idx);
                if (view == tree) {
                  menu.addAction("新建活页本", this, [this] { add(nullptr); });
                  if (tree->currentItem())
                    menu.addAction("新建文档", this, [this] {
                      if (tree->currentItem())
                        add(tree->currentItem());
                    });
                  Item *target = idx.isValid() ? tree->itemFromIndex(idx)
                                               : tree->currentItem();
                  if (target) {
                    menu.addSeparator();
                    menu.addAction(mountFiles);
                    menu.addAction(mountFolder);
                  }
                }
                if (idx.isValid()) {
                  if (view == branch) {
                    const QList<Item *> selected = selectedBranchEntries();
                    if (!selected.isEmpty()) {
                      menu.addAction("移动到…", this,
                                     [this] { moveSelectedEntries(); });
                    }
                    if (selected.size() == 1 && isLinkedItem(selected.first())) {
                      Item *linked = selected.first();
                      menu.addAction("重新加载", this,
                                     [this, linked] {
                                       reloadExternal(linked);
                                     });
                      menu.addAction("重新定位…", this,
                                     [this, linked] {
                                       relocateExternal(linked);
                                     });
                    }
                  }
                  menu.addAction(rename);
                  menu.addAction(del);
                }
                menu.exec(view->viewport()->mapToGlobal(p));
              });
    }
  }

bool Diary::preserveCorruptIndex() {
    QString error;
    if (!store.preserveCorruptIndex(&error)) {
      QMessageBox::critical(
          this, "无法恢复",
          QStringLiteral("无法保留损坏的索引文件，已中止恢复，以免覆盖原文件：\n"
                         "%1\n%2")
              .arg(store.indexPath(), error));
      return false;
    }
    return true;
  }

bool Diary::start() {
    const qint64 staleLockTimeMs = 30000;
    lock.setStaleLockTime(int(staleLockTimeMs));
    if (!lock.tryLock()) {
      if (lock.error() == QLockFile::PermissionError) {
        QMessageBox::critical(
            this, "无法打开",
            "数据目录不可写：\n" + store.directory());
        return false;
      }
      qint64 pid = 0;
      QString hostname, appname;
      const bool hasInfo = lock.getLockInfo(&pid, &hostname, &appname);
      bool ownerAliveKnown = false;
      bool ownerAlive = false;
#ifdef Q_OS_LINUX
      if (hasInfo && pid > 0 && hostname == QSysInfo::machineHostName()) {
        ownerAliveKnown = true;
        ownerAlive = QFile::exists(QStringLiteral("/proc/%1").arg(pid));
      }
#endif
      const QFileInfo lockInfo(lock.fileName());
      // -1 is reserved for "file gone": a timestamp in the future
      // (clock skew) clamps to fresh (0) instead of looking like
      // the missing-file sentinel.
      const qint64 lockAgeMs =
          lockInfo.exists() ? qMax<qint64>(0, lockInfo.lastModified().msecsTo(
                                                  QDateTime::currentDateTime()))
                            : -1;
      const bool stale = lockFileIsStale(hasInfo, ownerAliveKnown,
                                         ownerAlive, lockAgeMs,
                                         staleLockTimeMs);
      if (stale) {
        lock.removeStaleLockFile();
        if (!lock.tryLock()) {
          QMessageBox::warning(this, "无法打开",
                               "无法取得日记写入锁，请检查数据目录权限。");
          return false;
        }
      } else {
        QMessageBox::warning(
            this, "无法打开",
            QString("日记已在另一个 Guidance 窗口打开（PID %1）。").arg(pid));
        return false;
      }
    }
    bool structureNormalized = false;
    {
      // Loading populates item roles and may create the initial entry;
      // neither is a user edit and must not dirty the diary/start autosave.
      // A recovered index still marks itself dirty explicitly below.
      QSignalBlocker block(tree);
      if (QFile::exists(store.indexPath())) {
        EntryRecord root;
        QString loadFailure;
        const bool loadedOk =
            store.loadIndexFile(&root, store.indexPath(), &loadFailure);
        if (!loadedOk) {
          const QString dir = store.directory();
          QSet<QString> triedBackups;
          bool recovered = false;
          while (!recovered) {
            const QString backup = store.latestBackup(triedBackups);
            QMessageBox box(this);
            box.setIcon(QMessageBox::Critical);
            box.setWindowTitle("读取失败");
            box.setText("日记索引损坏或无法读取：\n" + store.indexPath());
            box.setInformativeText(
                QStringLiteral(
                    "原文件不会被删除。可以恢复最近备份，或仅根据 entries/ "
                    "中的文档文件重建索引（会丢失嵌套层级）。%1")
                    .arg(loadFailure.isEmpty()
                             ? QString()
                             : QStringLiteral("\n具体原因：") + loadFailure));
            QPushButton *restoreButton = nullptr;
            if (!backup.isEmpty()) {
              const QString when = backupTimestampText(backup);
              restoreButton = box.addButton(
                  when.isEmpty()
                      ? QStringLiteral("恢复最近备份")
                      : QStringLiteral("恢复最近备份（%1）").arg(when),
                  QMessageBox::AcceptRole);
            }
            auto *rebuildButton =
                box.addButton("从文档文件重建", QMessageBox::AcceptRole);
            box.addButton("取消", QMessageBox::RejectRole);
            box.exec();
            if (box.clickedButton() == restoreButton && restoreButton) {
              triedBackups.insert(backup);
              // Verify the backup read-only first. Only once it loads
              // may the corrupt index move aside; on failure (or if
              // the user later cancels) diary.json stays in place so
              // the next start offers recovery again.
              EntryRecord backupRoot;
              QString backupFailure;
              const auto attempt = recoverThenPreserve(
                  [&] {
                    return store.loadIndexFile(&backupRoot, backup,
                                               &backupFailure);
                  },
                  [&] { return preserveCorruptIndex(); });
              if (attempt.recovered && !attempt.preserved)
                return false;
              if (attempt.recovered)
                root = backupRoot;
              recovered = attempt.recovered;
              if (!recovered) {
                loadFailure = backupFailure;
                QMessageBox::warning(
                    this, "恢复备份失败",
                    QStringLiteral("备份无法恢复：\n%1\n%2被引用的文档文件可能"
                                   "已不存在。可尝试更早的备份，或从文档文件"
                                   "重建。")
                        .arg(backup,
                             backupFailure.isEmpty()
                                 ? QString()
                                 : QStringLiteral("原因：") + backupFailure +
                                       QStringLiteral("\n")));
              } else {
                // Entries created after this backup are not in its
                // index: surface how many there are (they are kept,
                // never deleted) instead of silently ignoring them.
                const int untracked = store.countUntrackedEntryFiles();
                if (untracked > 0)
                  QMessageBox::information(
                      this, "恢复备份",
                      QStringLiteral("已从备份恢复索引。\n备份之后新建的 %1 "
                                     "个文档文件未被该备份索引引用，它们不会"
                                     "被删除；如需恢复它们，可在下次启动时"
                                     "选择“从文档文件重建”。")
                          .arg(untracked));
              }
            } else if (box.clickedButton() == rebuildButton) {
              // Same ordering as backup restore: rebuild fully first,
              // preserve the corrupt index only on success. A failed
              // rebuild leaves diary.json untouched for the next loop
              // iteration and the next start.
              EntryRecord rebuiltRoot;
              int skipped = 0;
              const auto attempt = recoverThenPreserve(
                  [&] { return store.rebuildFromEntries(&rebuiltRoot, &skipped); },
                  [&] { return preserveCorruptIndex(); });
              if (attempt.recovered && !attempt.preserved)
                return false;
              if (attempt.recovered)
                root = rebuiltRoot;
              recovered = attempt.recovered;
              if (!recovered)
                QMessageBox::warning(
                    this, "重建失败",
                    skipped > 0
                        ? QStringLiteral(
                              "entries/ 中没有可用的文档文件（跳过了 %1 "
                              "个无法读取或格式非法的文件）。")
                              .arg(skipped)
                        : QStringLiteral("entries/ 中没有可用的文档文件。"));
              else if (skipped > 0)
                QMessageBox::warning(
                    this, "重建部分完成",
                    QStringLiteral("已恢复 %1 个文档，但跳过了 %2 "
                                   "个无法读取或格式非法的文件；跳过的文件仍"
                                   "保留在 entries/ 中。")
                        .arg(rebuiltRoot.children.size())
                        .arg(skipped));
            } else {
              return false;
            }
          }
          changed();
        }
        structureNormalized = normalizeNotebookStructure(&root);
        populateTreeFromRecords(root, tree->invisibleRootItem());
      } else {
        new Entry(tree->invisibleRootItem(), "今天");
      }
    }
    if (structureNormalized)
      changed();
    tree->sortAbout();
    if (Item *restored = restoredLastSelectedEntry(
            tree->invisibleRootItem(), store.directory()))
      selectRestoredEntry(tree, branch, restored);
    else if (tree->topLevelItemCount())
      tree->setCurrentItem(tree->topLevelItem(0));
    else {
      branch->showBranch(nullptr);
      select(nullptr);
    }
    text->setFocus();
    return true;
  }
