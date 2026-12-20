#include "diary_window.h"
#include "assetrefs.h"
#include "entry_files.h"
#include "path_utils.h"
#include "preferences.h"
#include "stale_lock.h"
#include <QtWidgets>

void Diary::changed() {
    dirty = true;
    timer.start(kAutosaveDelayMs);
  }

bool Diary::save() {
    timer.stop();
    // Flush debounced editor serialization first (auto-save,
    // Ctrl+S, close and data-location switch all land here); the
    // edited callback marks the diary dirty, so the flushed edit
    // is included below instead of being lost.
    text->flushPendingEdits();
    // Flushing may emit edited() -> changed() and restart the timer;
    // save() owns the write from here on.
    timer.stop();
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

void Diary::select(Item *item) {
    if (active && active == item)
      return;
    // Deliver the outgoing entry's pending edits to it before
    // active (and thus the edited callback's target) changes.
    text->flushPendingEdits();
    active = item;
    text->setEnabled(item != nullptr);
    text->load(item ? item->data(0, Body).toString() : QString(),
               item ? item->data(0, Rich).toString() : QString());
  }

void Diary::add(Item *parent) {
    auto *item = new Entry(parent ? parent : tree->invisibleRootItem(), "");
    if (parent) {
      tree->expandItem(parent);
      tree->scrollToItem(item);
      if (parent->parent())
        branch->expand(tree->indexFromItem(parent));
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

void Diary::remove(Item *item) {
    if (!item)
      return;
    if (QMessageBox::question(this, "删除词条",
                              "删除当前词条？子词条将移到上一级。",
                              QMessageBox::Yes | QMessageBox::No,
                              QMessageBox::No) != QMessageBox::Yes)
      return;
    const bool selectedInTree = (tree->currentItem() == item);
    const bool top = !item->parent();
    auto *parent = top ? tree->invisibleRootItem() : item->parent();
    int index = parent->indexOfChild(item);
    if (active == item)
      active = nullptr;
    if (selectedInTree)
      tree->setCurrentItem(nullptr);
    else
      branch->selectionModel()->clear();
    auto children = item->takeChildren();
    delete item;
    parent->insertChildren(index, children);
    auto *next = parent->child(qMin(index, parent->childCount() - 1));
    if (top) {
      tree->sortAbout();
      tree->setCurrentItem(next);
    } else if (selectedInTree) {
      if (next) {
        tree->setCurrentItem(next);
      } else if (parent->parent()) {
        tree->setCurrentItem(parent);
      } else {
        tree->setCurrentItem(nullptr);
      }
      tree->expandItem(parent);
    } else if (next) {
      branch->selectItem(next);
    } else if (parent->parent()) {
      branch->selectItem(parent);
    } else {
      // The parent is a top-level entry here, but never hand the
      // tree's invisible root to select() as if it were an entry:
      // selecting nothing (editor disabled) is the safe boundary.
      select(parent != tree->invisibleRootItem() ? parent : nullptr);
    }
    changed();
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
    connect(&timer, &QTimer::timeout, this, [this] { save(); });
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
    connect(tree, &Tree::itemChanged, this, &Diary::changed);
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
    auto *root = addAction("词条", QKeySequence::New, this,
                           [this] { add(nullptr); });
    root->setToolTip("新建词条");
    text->setupFileActions([this] { add(nullptr); }, [this] { save(); });
    auto *child =
        addAction("二级词条", QKeySequence("Ctrl+Alt+N"), this, [this] {
          if (tree->currentItem())
            add(tree->currentItem());
        });
    child->setToolTip("新建二级词条");
    auto *leftChild = addAction("新建二级词条", this, [this] {
      if (tree->currentItem())
        add(tree->currentItem());
    });
    auto *nested = addAction("新建子词条", this, [this] {
      if (branch->current())
        add(branch->current());
    });
    root->setIcon(text->icon("M4 12h16M12 4v16"));
    child->setIcon(root->icon());
    leftChild->setIcon(text->icon("M5 3v11h8M16 10v9M11 14.5h10"));
    nested->setIcon(leftChild->icon());
    auto refresh = [this, child, leftChild, nested] {
      child->setEnabled(tree->currentItem());
      leftChild->setEnabled(tree->currentItem());
      nested->setEnabled(branch->current());
    };
    connect(tree, &Tree::currentItemChanged, this, refresh);
    connect(branch->selectionModel(), &QItemSelectionModel::currentChanged,
            this, refresh);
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
        bar->addAction(leftChild);
        if (auto *childButton = qobject_cast<QToolButton *>(
                bar->widgetForAction(leftChild)))
          childButton->setToolTip("新建二级词条");
      } else {
        bar->addAction(nested);
      }
      auto *rename =
          bar->addAction(text->icon("M4 16L16 4l4 4L8 20l-5 1zM13 7l4 4"),
                         "重命名", view, [view] {
                           view->setFocus();
                           view->edit(view->currentIndex());
                         });
      auto *del =
          view->addAction("删除词条", QKeySequence::Delete, this, [this, view] {
            remove(tree->itemFromIndex(view->currentIndex()));
          });
      del->setShortcutContext(Qt::WidgetShortcut);
      del->setIcon(
          text->icon("M3 6h18M9 6V3h6v3M6 6l1 15h10l1-15M10 10v7M14 10v7"));
      bar->addAction(del);
      auto updateButtons = [view, rename, del] {
        rename->setEnabled(view->currentIndex().isValid());
        del->setEnabled(view->currentIndex().isValid());
      };
      connect(view->selectionModel(), &QItemSelectionModel::currentChanged,
              this, updateButtons);
      connect(tree, &Tree::currentItemChanged, this, updateButtons);
      updateButtons();
      view->setContextMenuPolicy(Qt::CustomContextMenu);
      connect(view, &QTreeView::customContextMenuRequested, this,
              [this, view, root, child, nested, rename, del](QPoint p) {
                auto idx = view->indexAt(p);
                QMenu menu;
                if (idx.isValid())
                  view->setCurrentIndex(idx);
                if (view == tree)
                  menu.addAction("新建词条", this, [this] { add(nullptr); });
                if (tree->currentItem())
                  menu.addAction("新建二级词条", this, [this] {
                    if (tree->currentItem())
                      add(tree->currentItem());
                  });
                if (idx.isValid()) {
                  if (view == branch)
                    menu.addAction("新建子词条", this, [this] {
                      if (branch->current())
                        add(branch->current());
                    });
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
                    "中的词条文件重建索引（会丢失嵌套层级）。%1")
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
                box.addButton("从词条文件重建", QMessageBox::AcceptRole);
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
                    QStringLiteral("备份无法恢复：\n%1\n%2被引用的词条文件可能"
                                   "已不存在。可尝试更早的备份，或从词条文件"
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
                                     "个词条文件未被该备份索引引用，它们不会"
                                     "被删除；如需恢复它们，可在下次启动时"
                                     "选择“从词条文件重建”。")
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
                              "entries/ 中没有可用的词条文件（跳过了 %1 "
                              "个无法读取或格式非法的文件）。")
                              .arg(skipped)
                        : QStringLiteral("entries/ 中没有可用的词条文件。"));
              else if (skipped > 0)
                QMessageBox::warning(
                    this, "重建部分完成",
                    QStringLiteral("已恢复 %1 个词条，但跳过了 %2 "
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
        populateTreeFromRecords(root, tree->invisibleRootItem());
      } else {
        new Entry(tree->invisibleRootItem(), "今天");
      }
    }
    tree->sortAbout();
    tree->expandAll();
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
