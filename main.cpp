#include "assetrefs.h"
#include "editor.h"
#include "tree.h"
#include <QSet>

static QString resolveDataDirectory() {
  const QString key = preferences().value("dataLocation", "home").toString();
  const QString dir = dataDirForLocationKey(key);
  QDir().mkpath(dir);
  return dir;
}

class Diary : public QMainWindow {
  QSplitter *split = new QSplitter;
  Tree *tree = new Tree;
  Branch *branch = new Branch(tree);
  Item *active = nullptr;
  Editor *text = new Editor;
  const QString path;
  QLockFile lock;
  QTimer timer, layoutTimer;
  bool dirty = false;
  // Entry files this session has loaded or written (original case).
  // save() only ever deletes tracked files that are no longer used,
  // so untracked files (e.g. created after a restored backup) survive.
  QSet<QString> trackedEntryFiles;

  static Item *create(Item *parent, const QString &title,
                      const QString &body = {}) {
    auto *item = new Entry(parent, title);
    item->setData(0, Body, body);
    return item;
  }
  // entryBaseNameForTitle/allocateEntryRelPath/writeJson live in
  // formatting.h; `used` there holds case-folded paths
  // (case-insensitive filesystems), and writeJson is shared by the
  // index and entry files so both get owner-only permissions.
  QJsonObject saveEntry(Item *item, const QString &dir, QSet<QString> &used,
                        const QSet<QString> &existingOnDisk, bool &ok,
                        int depth = 0, QSet<QString> *written = nullptr) {
    if (!ok)
      return {};
    if (depth > 64) {
      QMessageBox::critical(this, "保存失败", "词条嵌套层级过深。");
      ok = false;
      return {};
    }
    const QString title = item->text(0);
    const QString storedFile = item->data(0, EntryFile).toString();
    const QString storedTitle = item->data(0, EntryTitle).toString();
    QString rel;
    // storedFile reuse deliberately ignores existingOnDisk: it is
    // this entry's own already-tracked file. Only fresh allocations
    // must avoid overwriting untracked files left on disk (e.g.
    // after restoring an older backup).
    if (!storedFile.isEmpty() && storedTitle == title &&
        storedFile.startsWith(QStringLiteral("entries/")) &&
        !used.contains(storedFile.toCaseFolded()))
      rel = storedFile;
    else
      rel = allocateEntryRelPath(entryBaseNameForTitle(title), used,
                                 existingOnDisk);
    used.insert(rel.toCaseFolded());
    if (written)
      written->insert(rel);
    const QString absolute = QDir(dir).filePath(rel);
    if (!QDir().mkpath(QFileInfo(absolute).absolutePath())) {
      QMessageBox::critical(this, "保存失败", "无法创建目录：\n" + absolute);
      ok = false;
      return {};
    }
    const QJsonObject entry{{"title", title},
                            {"body", item->data(0, Body).toString()},
                            {"rich", item->data(0, Rich).toString()}};
    QString error;
    if (!writeJson(absolute, entry, &error)) {
      QMessageBox::critical(this, "保存失败", absolute + "\n" + error);
      ok = false;
      return {};
    }
    item->setData(0, EntryFile, rel);
    item->setData(0, EntryTitle, title);
    QJsonArray children;
    for (int i = 0; i < item->childCount(); ++i) {
      const auto child = saveEntry(item->child(i), dir, used,
                                   existingOnDisk, ok, depth + 1, written);
      if (!ok)
        return {};
      children.append(child);
    }
    return QJsonObject{{"title", title}, {"file", rel}, {"children", children}};
  }
  static bool decodeFiles(Item *parent, const QJsonArray &array,
                          const QString &dir, int depth = 0,
                          QSet<QString> *tracked = nullptr,
                          QString *failure = nullptr) {
    auto fail = [failure](const QString &reason) {
      if (failure)
        *failure = reason;
      return false;
    };
    if (depth > 64)
      return fail(QStringLiteral("词条嵌套层级过深"));
    for (const auto &value : array) {
      const auto obj = value.toObject();
      if (!obj["title"].isString() || !obj["file"].isString() ||
          !obj["children"].isArray())
        return fail(QStringLiteral("索引中的词条记录格式非法"));
      const QString rel = QDir::cleanPath(obj["file"].toString());
      if (rel.isEmpty() || QDir::isAbsolutePath(rel) || rel == ".." ||
          rel.startsWith("../") ||
          !rel.startsWith(QStringLiteral("entries/")))
        return fail(QStringLiteral("索引引用了词条目录外的文件：%1").arg(rel));
      const QString absolute = QDir(dir).filePath(rel);
      if (!pathInsideDirectory(dir, absolute))
        return fail(QStringLiteral("词条文件路径越界：%1").arg(rel));
      QFile file(absolute);
      if (file.size() > 64 * 1024 * 1024 || !file.open(QIODevice::ReadOnly))
        return fail(QStringLiteral("词条文件缺失或无法读取：%1").arg(rel));
      const auto doc = QJsonDocument::fromJson(file.readAll());
      if (!doc.isObject())
        return fail(QStringLiteral("词条文件 JSON 非法：%1").arg(rel));
      const auto entry = doc.object();
      if (!entry["body"].isString() ||
          (entry.contains("rich") && !entry["rich"].isString()))
        return fail(QStringLiteral("词条文件内容格式非法：%1").arg(rel));
      auto *item =
          create(parent, obj["title"].toString(), entry["body"].toString());
      item->setData(0, Rich, entry["rich"].toString());
      item->setData(0, EntryFile, rel);
      item->setData(0, EntryTitle, obj["title"].toString());
      if (tracked)
        tracked->insert(rel);
      if (!decodeFiles(item, obj["children"].toArray(), dir, depth + 1,
                       tracked, failure))
        return false;
    }
    return true;
  }
  void changed() {
    dirty = true;
    timer.start(350);
  }
  bool save() {
    timer.stop();
    if (!dirty)
      return true;
    QSignalBlocker block(tree);
    const QString dir = QFileInfo(path).absolutePath();
    if (!QDir().mkpath(QDir(dir).filePath("entries"))) {
      QMessageBox::critical(this, "保存失败",
                            "无法创建目录：\n" +
                                QDir(dir).filePath("entries"));
      return false;
    }
    if (!backupIndex(dir)) {
      QMessageBox::critical(this, "保存失败",
                            "无法备份现有索引，已停止保存：\n" + path);
      return false;
    }
    // Snapshot entry files already on disk (case-folded) before any
    // allocation writes. Fresh names must avoid these so an
    // untracked file (e.g. created after a restored backup) is
    // never overwritten; storedFile reuse is unaffected (see
    // saveEntry) and the snapshot is not merged into `used`.
    QSet<QString> existingOnDisk;
    const QStringList diskEntries =
        QDir(QDir(dir).filePath("entries"))
            .entryList({"*.json"}, QDir::Files);
    for (const QString &name : diskEntries)
      existingOnDisk.insert(
          (QStringLiteral("entries/") + name).toCaseFolded());
    QSet<QString> used, written;
    bool ok = true;
    QJsonArray about;
    auto *root = tree->invisibleRootItem();
    for (int i = 0; i < root->childCount() && ok; ++i)
      about.append(saveEntry(root->child(i), dir, used, existingOnDisk, ok,
                             0, &written));
    if (!ok)
      return false;
    const QJsonObject index{{"format", 2}, {"about", about}};
    QString error;
    if (!writeJson(path, index, &error)) {
      QMessageBox::critical(this, "保存失败", path + "\n" + error);
      return false;
    }
    // Only delete files this session loaded/wrote that are no longer
    // referenced. Untracked files under entries/ (e.g. entries created
    // after a restored backup) are left for a later rebuild/manual
    // recovery instead of being silently removed.
    for (const QString &rel : staleTrackedEntryFiles(trackedEntryFiles, used))
      QFile::remove(QDir(dir).filePath(rel));
    trackedEntryFiles = written;
    dirty = false;
    return true;
  }
  void select(Item *item) {
    if (active && active == item)
      return;
    active = item;
    text->setEnabled(item != nullptr);
    text->load(item ? item->data(0, Body).toString() : QString(),
               item ? item->data(0, Rich).toString() : QString());
  }
  void add(Item *parent) {
    auto *item = create(parent ? parent : tree->invisibleRootItem(), "");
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
  void remove(Item *item) {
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
      select(parent);
    }
    changed();
  }
  void layoutDefaultToolbars() {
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
  void saveLayoutState() {
    preferences().setValue("toolbars", QMainWindow::saveState());
    preferences().setValue("columns", split->saveState());
    preferences().sync();
  }
  void resetDefaultLayout() {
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
  bool eventFilter(QObject *watched, QEvent *event) override {
    if (event->type() == QEvent::MouseButtonRelease) {
      if (auto *widget = qobject_cast<QWidget *>(watched)) {
        for (QWidget *p = widget; p && p != this; p = p->parentWidget()) {
          if (qobject_cast<QToolBar *>(p)) {
            if (isVisible())
              layoutTimer.start(150);
            break;
          }
        }
      }
    }
    return QMainWindow::eventFilter(watched, event);
  }
  void showEvent(QShowEvent *event) override {
    QMainWindow::showEvent(event);
    text->matchMenuBarStyle();
  }
  bool switchDataLocation(const QString &key) {
    const QString target = dataDirForLocationKey(key);
    if (!save())
      return false;
    preferences().setValue("dataLocation", key);
    preferences().sync();
    QMessageBox::information(
        this, "数据保存位置",
        QString("数据位置已设置为：\n%1\n原目录的数据不会移动或复制。\n重新启动 Guidance 后生效。")
            .arg(target));
    return true;
  }
  // In-memory references come from the loaded tree; the on-disk half
  // (including untracked entry files) is scanned by assetrefs.h.
  static bool collectItemAssetRefs(Item *item, QSet<QString> &refs,
                                   QStringList &sources) {
    bool complete = collectAssetRefsFromRich(item->data(0, Rich).toString(),
                                             refs, &sources);
    collectAssetRefsFromText(item->data(0, Body).toString(), refs, &sources);
    for (int i = 0; i < item->childCount(); ++i)
      complete =
          collectItemAssetRefs(item->child(i), refs, sources) && complete;
    return complete;
  }
  void cleanupUnusedAssets() {
    QSet<QString> referenced;
    QStringList sources;
    bool complete = true;
    for (int i = 0; i < tree->topLevelItemCount(); ++i)
      complete = collectItemAssetRefs(tree->topLevelItem(i), referenced,
                                      sources) &&
                 complete;
    // Skipped entirely when any entry that should be scanned could
    // not be (assetrefs.h), so untracked entries' assets survive.
    removeUnreferencedAssets(QFileInfo(path).absolutePath(), referenced,
                             complete, sources);
  }
  void closeEvent(QCloseEvent *event) override {
    tree->setFocus(); // Commit an in-progress rename before writing.
    preferences().setValue("window", saveGeometry());
    saveLayoutState();
    if (!save()) {
      event->ignore();
      return;
    }
    // Only a successfully saved diary may record its selection, so
    // the restored entry on the next start is one that reached disk.
    persistLastSelectedEntryFile(
        true, active ? active->data(0, EntryFile).toString() : QString(),
        QFileInfo(path).absolutePath());
    // Images whose reference count has dropped to zero are kept for the
    // session so Ctrl+Z still works; finally release them on close.
    cleanupUnusedAssets();
  }

public:
  explicit Diary(const QString &dir)
      : path(dir + "/diary.json"), lock(dir + "/diary.lock") {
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
    restoreGeometry(preferences().value("window").toByteArray());
    QMainWindow::restoreState(preferences().value("toolbars").toByteArray());
    split->restoreState(preferences().value("columns").toByteArray());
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
          layoutTimer.start(120);
      });
      connect(bar, &QToolBar::orientationChanged, this, [this] {
        if (isVisible())
          layoutTimer.start(120);
      });
      connect(bar, &QToolBar::visibilityChanged, this, [this] {
        if (isVisible())
          layoutTimer.start(120);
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
  void clearTreeItems() {
    auto *root = tree->invisibleRootItem();
    while (root->childCount()) {
      auto *item = root->takeChild(0);
      delete item;
    }
  }
  bool loadIndexFile(const QString &indexPath, QString *failure = nullptr) {
    clearTreeItems();
    QFile file(indexPath);
    if (file.size() > 64 * 1024 * 1024 || !file.open(QIODevice::ReadOnly)) {
      if (failure)
        *failure = QStringLiteral("无法读取索引文件（不存在、过大或不可读）");
      return false;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    const auto obj = doc.object();
    if (!doc.isObject() || obj["format"].toInt() != 2 ||
        !obj["about"].isArray()) {
      if (failure)
        *failure = QStringLiteral("索引 JSON 非法或格式不支持");
      return false;
    }
    QSet<QString> loaded;
    QString decodeFailure;
    QSignalBlocker block(tree);
    if (!decodeFiles(tree->invisibleRootItem(), obj["about"].toArray(),
                     QFileInfo(path).absolutePath(), 0, &loaded,
                     &decodeFailure)) {
      clearTreeItems();
      if (failure)
        *failure = decodeFailure;
      qWarning("Failed to load index %s: %s", qPrintable(indexPath),
               qPrintable(decodeFailure));
      return false;
    }
    trackedEntryFiles = loaded;
    return true;
  }
  // Copy the current index aside before it is overwritten; keep the
  // newest five backups (lexicographic order matches the timestamp).
  bool backupIndex(const QString &dir) {
    if (!QFile::exists(path))
      return true;
    const QString stamp =
        QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss-zzz");
    // Two saves in the same millisecond must not collide on (or
    // fail because of) an existing backup name.
    const QString dest = uniqueStampedPath(dir, QStringLiteral("diary.before-"),
                                           stamp, QStringLiteral(".json"));
    if (!QFile::copy(path, dest))
      return false;
    const QStringList backups =
        QDir(dir).entryList({"diary.before-*.json"}, QDir::Files, QDir::Name);
    for (int i = 0; i + 5 < backups.size(); ++i)
      QFile::remove(QDir(dir).filePath(backups.at(i)));
    return true;
  }
  QString latestBackup(const QString &dir, const QSet<QString> &tried) {
    const QStringList backups =
        QDir(dir).entryList({"diary.before-*.json"}, QDir::Files, QDir::Name);
    for (int i = backups.size() - 1; i >= 0; --i) {
      const QString full = QDir(dir).filePath(backups.at(i));
      if (!tried.contains(full))
        return full;
    }
    return {};
  }
  // Move the unreadable index aside before any auto-save can overwrite
  // it. Callers invoke this only after a recovery path has fully
  // succeeded and always before changed() starts the auto-save timer,
  // so backupIndex() can never treat the corrupt file as a new backup.
  // Returns false (and reports) when the rename fails, so callers
  // abort recovery instead of destroying the original file.
  bool preserveCorruptIndex(const QString &dir) {
    QString error;
    if (!moveCorruptIndexAside(dir, path, nullptr, &error)) {
      QMessageBox::critical(
          this, "无法恢复",
          QStringLiteral("无法保留损坏的索引文件，已中止恢复，以免覆盖原文件：\n"
                         "%1\n%2")
              .arg(path, error));
      return false;
    }
    return true;
  }
  bool rebuildFromEntries(const QString &dir) {
    clearTreeItems();
    QSignalBlocker block(tree);
    QDir entries(QDir(dir).filePath("entries"));
    const QStringList names =
        entries.entryList({"*.json"}, QDir::Files, QDir::Name);
    int created = 0;
    QSet<QString> loaded;
    for (const QString &name : names) {
      QFile file(entries.filePath(name));
      if (file.size() > 64 * 1024 * 1024 || !file.open(QIODevice::ReadOnly))
        continue;
      const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
      if (!doc.isObject())
        continue;
      const auto entry = doc.object();
      if (!entry["body"].isString() ||
          (entry.contains("rich") && !entry["rich"].isString()))
        continue;
      QString title = entry["title"].toString();
      if (title.isEmpty())
        title = name.left(name.size() - 5);
      auto *item = create(tree->invisibleRootItem(), title,
                          entry["body"].toString());
      item->setData(0, Rich, entry["rich"].toString());
      item->setData(0, EntryFile, "entries/" + name);
      item->setData(0, EntryTitle, title);
      loaded.insert(QStringLiteral("entries/") + name);
      ++created;
    }
    if (!created)
      clearTreeItems();
    trackedEntryFiles = loaded;
    return created > 0;
  }
  bool start() {
    lock.setStaleLockTime(30000);
    if (!lock.tryLock()) {
      if (lock.error() == QLockFile::PermissionError) {
        QMessageBox::critical(
            this, "无法打开",
            "数据目录不可写：\n" + QFileInfo(path).absolutePath());
        return false;
      }
      qint64 pid = 0;
      QString hostname, appname;
      const bool hasInfo = lock.getLockInfo(&pid, &hostname, &appname);
      bool stale = !hasInfo;
#ifdef Q_OS_LINUX
      if (hasInfo && pid > 0 && hostname == QSysInfo::machineHostName())
        stale = !QFile::exists(QStringLiteral("/proc/%1").arg(pid));
#endif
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
    if (QFile::exists(path)) {
      QString loadFailure;
      if (!loadIndexFile(path, &loadFailure)) {
        const QString dir = QFileInfo(path).absolutePath();
        QSet<QString> triedBackups;
        bool recovered = false;
        while (!recovered) {
          const QString backup = latestBackup(dir, triedBackups);
          QMessageBox box(this);
          box.setIcon(QMessageBox::Critical);
          box.setWindowTitle("读取失败");
          box.setText("日记索引损坏或无法读取：\n" + path);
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
            QString backupFailure;
            const auto attempt = recoverThenPreserve(
                [&] { return loadIndexFile(backup, &backupFailure); },
                [&] { return preserveCorruptIndex(dir); });
            if (attempt.recovered && !attempt.preserved)
              return false;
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
              const int untracked =
                  countUntrackedEntryFiles(dir, trackedEntryFiles);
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
            const auto attempt = recoverThenPreserve(
                [&] { return rebuildFromEntries(dir); },
                [&] { return preserveCorruptIndex(dir); });
            if (attempt.recovered && !attempt.preserved)
              return false;
            recovered = attempt.recovered;
            if (!recovered)
              QMessageBox::warning(this, "重建失败",
                                   "entries/ 中没有可用的词条文件。");
          } else {
            return false;
          }
        }
        changed();
      }
    } else {
      create(tree->invisibleRootItem(), "今天");
    }
    tree->sortAbout();
    tree->expandAll();
    if (Item *restored = restoredLastSelectedEntry(
            tree->invisibleRootItem(), QFileInfo(path).absolutePath()))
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
};

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  QImageReader::setAllocationLimit(128);
  systemStyleName() = QApplication::style()->objectName();
  app.setApplicationName("Guidance");
  applyInterfaceStyle(preferences().value("style", "Fusion").toString());
  dataDirectory() = resolveDataDirectory();
  const QString dir = dataDirectory();
  if (!QDir().mkpath(dir)) {
    QMessageBox::critical(nullptr, "无法创建数据目录", dir);
    return 1;
  }
  Diary diary(dir);
  if (!diary.start())
    return 1;
  diary.show();
  return app.exec();
}
