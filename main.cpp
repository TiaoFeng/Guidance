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

  static Item *create(Item *parent, const QString &title,
                      const QString &body = {}) {
    auto *item = new Entry(parent, title);
    item->setData(0, Body, body);
    return item;
  }
  static QString entryBaseName(const QString &title) {
    QString name = title.trimmed();
    name.remove(QRegularExpression(QStringLiteral("^关于\\s*")));
    name.replace(QRegularExpression(QStringLiteral(R"([/\\:*?"<>|\x00-\x1f])")),
                 "_");
    name.remove(QRegularExpression(QStringLiteral(R"(\.+$)")));
    name = name.trimmed();
    while (name.startsWith('.'))
      name.remove(0, 1);
    if (name.size() > 80)
      name.truncate(80);
    name = name.trimmed();
    return name.isEmpty() ? QStringLiteral("未命名") : name;
  }
  static QString allocateEntryFile(const QString &base, QSet<QString> &used) {
    for (int n = 1;; ++n) {
      const QString stem =
          n == 1 ? base : base + "-" + QString::number(n);
      const QString rel = QStringLiteral("entries/") + stem + ".json";
      if (!used.contains(rel))
        return rel;
    }
  }
  static bool writeJson(const QString &filePath, const QJsonObject &object,
                        QString *error = nullptr) {
    const QByteArray data = QJsonDocument(object).toJson();
    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly) ||
        !file.setPermissions(QFileDevice::ReadOwner |
                             QFileDevice::WriteOwner) ||
        file.write(data) != data.size() || !file.commit()) {
      if (error)
        *error = file.errorString();
      return false;
    }
    return true;
  }
  QJsonObject saveEntry(Item *item, const QString &dir, QSet<QString> &used,
                        bool &ok) {
    if (!ok)
      return {};
    const QString title = item->text(0);
    const QString storedFile = item->data(0, EntryFile).toString();
    const QString storedTitle = item->data(0, EntryTitle).toString();
    QString rel;
    if (!storedFile.isEmpty() && storedTitle == title &&
        !used.contains(storedFile))
      rel = storedFile;
    else
      rel = allocateEntryFile(entryBaseName(title), used);
    used.insert(rel);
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
      const auto child = saveEntry(item->child(i), dir, used, ok);
      if (!ok)
        return {};
      children.append(child);
    }
    return QJsonObject{{"title", title}, {"file", rel}, {"children", children}};
  }
  static bool decodeFiles(Item *parent, const QJsonArray &array,
                          const QString &dir) {
    for (const auto &value : array) {
      const auto obj = value.toObject();
      if (!obj["title"].isString() || !obj["file"].isString() ||
          !obj["children"].isArray())
        return false;
      const QString rel = QDir::cleanPath(obj["file"].toString());
      if (rel.isEmpty() || QDir::isAbsolutePath(rel) || rel == ".." ||
          rel.startsWith("../"))
        return false;
      QFile file(QDir(dir).filePath(rel));
      if (!file.open(QIODevice::ReadOnly))
        return false;
      const auto doc = QJsonDocument::fromJson(file.readAll());
      if (!doc.isObject())
        return false;
      const auto entry = doc.object();
      if (!entry["body"].isString() ||
          (entry.contains("rich") && !entry["rich"].isString()))
        return false;
      auto *item =
          create(parent, obj["title"].toString(), entry["body"].toString());
      item->setData(0, Rich, entry["rich"].toString());
      item->setData(0, EntryFile, rel);
      item->setData(0, EntryTitle, obj["title"].toString());
      if (!decodeFiles(item, obj["children"].toArray(), dir))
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
    QSet<QString> used;
    bool ok = true;
    QJsonArray about;
    auto *root = tree->invisibleRootItem();
    for (int i = 0; i < root->childCount() && ok; ++i)
      about.append(saveEntry(root->child(i), dir, used, ok));
    if (!ok)
      return false;
    const QJsonObject index{{"format", 2}, {"about", about}};
    QString error;
    if (!writeJson(path, index, &error)) {
      QMessageBox::critical(this, "保存失败", path + "\n" + error);
      return false;
    }
    QDir entries(QDir(dir).filePath("entries"));
    const QStringList existing = entries.entryList({"*.json"}, QDir::Files);
    for (const QString &name : existing) {
      const QString rel = QStringLiteral("entries/") + name;
      if (!used.contains(rel))
        QFile::remove(entries.filePath(name));
    }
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
  static void collectAssetRefs(const QString &text, QSet<QString> &refs) {
    static const QRegularExpression assetRe("assets/[A-Za-z0-9._-]+");
    auto it = assetRe.globalMatch(text);
    while (it.hasNext())
      refs.insert(it.next().captured(0));
  }
  static void collectItemAssetRefs(Item *item, QSet<QString> &refs) {
    const QString rich = item->data(0, Rich).toString();
    collectAssetRefs(rich, refs);
    collectAssetRefs(item->data(0, Body).toString(), refs);
    const int marker = rich.lastIndexOf("\n<!--Guidance:");
    if (marker >= 0) {
      QByteArray encoded = rich.mid(marker + 14).toUtf8();
      if (encoded.endsWith("-->"))
        encoded.chop(3);
      const auto blocks =
          QJsonDocument::fromJson(QByteArray::fromBase64(encoded)).array();
      for (const auto &block : blocks) {
        for (const auto &image : block.toObject()["images"].toArray()) {
          const auto values = image.toArray();
          if (values.size() >= 2)
            collectAssetRefs(values.at(1).toString(), refs);
        }
      }
    }
    for (int i = 0; i < item->childCount(); ++i)
      collectItemAssetRefs(item->child(i), refs);
  }
  void cleanupUnusedAssets() {
    const QString assetsPath =
        QDir(QFileInfo(path).absolutePath()).filePath("assets");
    QDir assets(assetsPath);
    if (!assets.exists())
      return;
    QSet<QString> referenced;
    for (int i = 0; i < tree->topLevelItemCount(); ++i)
      collectItemAssetRefs(tree->topLevelItem(i), referenced);
    const QStringList files = assets.entryList(QDir::Files);
    for (const QString &file : files)
      if (!referenced.contains("assets/" + file))
        QFile::remove(assets.filePath(file));
  }
  void closeEvent(QCloseEvent *event) override {
    tree->setFocus(); // Commit an in-progress rename before writing.
    preferences().setValue("window", saveGeometry());
    saveLayoutState();
    if (!save()) {
      event->ignore();
      return;
    }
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
    QFile file(path);
    if (file.exists()) {
      QJsonDocument doc;
      if (file.open(QIODevice::ReadOnly))
        doc = QJsonDocument::fromJson(file.readAll());
      QSignalBlocker block(tree);
      const auto obj = doc.object();
      const bool ok =
          doc.isObject() && obj["format"].toInt() == 2 &&
          obj["about"].isArray() &&
          decodeFiles(tree->invisibleRootItem(), obj["about"].toArray(),
                      QFileInfo(path).absolutePath());
      if (!ok) {
        QMessageBox::critical(this, "读取失败", path);
        return false;
      }
    } else {
      create(tree->invisibleRootItem(), "今天");
    }
    tree->sortAbout();
    tree->expandAll();
    if (tree->topLevelItemCount())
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
