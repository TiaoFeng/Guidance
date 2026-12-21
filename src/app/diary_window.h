#pragma once
#include "diary_store.h"
#include "editor.h"
#include "linked_document.h"
#include "tree.h"
#include <QHash>
#include <QLockFile>
#include <QMainWindow>
#include <QSplitter>
#include <QTimer>
#include <QList>

class QSplitter;

class Diary : public QMainWindow {
  QSplitter *split = new QSplitter;
  Tree *tree = new Tree;
  Branch *branch = new Branch(tree);
  Item *active = nullptr;
  Editor *text = new Editor;
  DiaryStore store;
  QLockFile lock;
  // Debounce delays: autosave after an edit, and layout-state
  // saves after toolbar moves (the mouse-release path waits a
  // little longer for the drag to settle).
  static constexpr int kAutosaveDelayMs = 350;
  static constexpr int kLayoutSaveDelayMs = 120;
  static constexpr int kLayoutSaveDelayAfterReleaseMs = 150;
  QTimer timer, layoutTimer;
  bool dirty = false;
  struct ExternalState {
    LinkedDocument doc;
    QString pendingText;
    bool dirty = false;
    bool valid = false;
  };
  QHash<Item *, ExternalState> externalStates;
  QString lastMountDir;

  void changed();
  bool save(bool includeExternal = true);
  bool saveExternal(Item *item);
  bool confirmLeaveExternal(Item *item);
  void discardExternalEdits(Item *item);
  void refreshLinkedItemMarker(Item *item);
  void refreshLinkedItemMarkers();
  void select(Item *item);
  void restoreSelection(Item *item);
  void updateWindowTitle();
  void loadLinkedItem(Item *item);
  void add(Item *parent);
  void remove(Item *item);
  void removeSelectedEntries();
  void removeTopLevelNotebook(Item *item);
  void removeDocument(Item *item);
  void moveSelectedEntries();
  bool chooseMoveDestination(Item **destination);
  QList<Item *> selectedBranchEntries() const;
  void mountExternalFiles(Item *target);
  void mountExternalFolder(Item *target);
  void mountExternalPaths(Item *notebook, const QStringList &paths);
  void relocateExternal(Item *item);
  void reloadExternal(Item *item);
  void clearExternalStates(Item *item);
  void layoutDefaultToolbars();
  void saveLayoutState();
  void resetDefaultLayout();
  bool eventFilter(QObject *watched, QEvent *event) override;
  void changeEvent(QEvent *event) override;
  void showEvent(QShowEvent *event) override;
  bool switchDataLocation(const QString &key);
  // In-memory references come from the loaded tree; the on-disk half
  // (including untracked entry files) is scanned by assetrefs.h.
  static bool collectItemAssetRefs(Item *item, QSet<QString> &refs,
                                   QStringList &sources);
  void cleanupUnusedAssets();
  void closeEvent(QCloseEvent *event) override;

public:
  explicit Diary(const QString &dir);
  // The dialog stays in Diary; DiaryStore performs the rename and
  // reports failure so recovery can abort before overwriting data.
  bool preserveCorruptIndex();
  bool start();
};
