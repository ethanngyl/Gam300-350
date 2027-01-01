/*!************************************************************************
\file MainWindow.h
\author Ethan Ng Yong Le
\par DP email: n.ethanyongle@digipen.edu
\par Course: csd3401f26
\par Software Engineering Project 5
\date 01-10-2026
\brief
Declares MainWindow, the editor shell. It hosts the 3D Viewport in the
centre and arranges the editor around it: menu bar, main toolbar, status
bar, and the dockable Scene (outliner), Inspector, Assets, My Models and
Console panels, plus the Account menu for signing in with a web
app account. It owns the scene-editing commands (import, select, rename,
delete, render mode, export) and scene files (new, open, save .gscene),
builds new models from photos or videos on this PC (Generate Model, no
server), loads .ply files, writes exports and saves/opens scenes on worker
threads, accepts .ply and .gscene drag-and-drop, and persists layout and
preferences with QSettings.
**************************************************************************/
#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QMainWindow>
#include <QPointer>
#include <QStringList>
#include <QUndoStack>

#include <memory>
#include <vector>

class QAction;
class QActionGroup;
class QDockWidget;
class QLabel;
class QMenu;
class QProgressBar;
class QThread;
class QTimer;
class QToolBar;

#include "metrics/FrameMetrics.h"
#include "splat/SplatTrimmer.h"
#include "ui/GenerateModelDialog.h" // GenerationFollowUp

struct JobStatus;
struct SplatVertex;
class LocalReconstruction;
class QPushButton;
class SplatModel;

class AssetBrowserPanel;
class BackendClient;
class ConsolePanel;
class InspectorPanel;
class OutlinerPanel;
class RemoteModelsPanel;
class StressTestPanel;
class Viewport;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    MainWindow();
    ~MainWindow() override;

    // Imports each .ply in paths (e.g. from the command line) and opens a
    // .gscene scene. Safe to call before the window is shown; loading starts
    // once the renderer exists.
    void openFiles(const QStringList& paths);

protected:
    void closeEvent(QCloseEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    //Only installed while a stress test runs: drops input aimed at anything but the stress test panel
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    // ---- construction ----
    void createActions();
    void createMenus();
    void createToolBar();
    void createDocks();
    void createStatusBar();
    QDockWidget* addPanelDock(const QString& title, const QString& objectName,
                              QWidget* panel, Qt::DockWidgetArea area);

    // ---- persistence ----
    void restoreSettings();
    void saveSettings() const;

    // ---- scene commands ----
    // Queues a .ply for import; files load one at a time on a worker thread.
    void importSplat(const QString& path);
    void startNextImport();
    // `original` holds the untrimmed data, or is empty if the import was not trimmed.
    // `trimData` is the values the import was trimmed with (stored on the model).
    // `sh` is the file's view-dependent colour (null if it has none).
    void finishImport(const QString& path, std::vector<SplatVertex>& splats, std::vector<SplatVertex>& original,
                      const TrimData& trimData, std::shared_ptr<const SplatShTable> sh);
    void generateStressTestSphere();               // adds a generated 1M-splat sphere to the scene
    void setMetricsRecording(bool on);             // starts / stops a frame metrics recording
    void showRecordingSummary(const FrameMetrics::RecordingSummary& summary); // non-modal results box
    void showTrimDialog();
    void applyDefaultTrim(const TrimData& trim);   // saves the global defaults used for new imports
    void applyModelTrim(const TrimData& trim);     // re-trims the selected model and stores the values on it
    void untrimModel();                            // restores the selected model's original splats
    void selectModel(int index);
    void renameModel(int index, const QString& name);
    void deleteSelectedModel();
    void toggleCropBox();      // shows the crop box around the selected model
    void applyCropBox();    // removes the splats the crop box selects from the selected model
    //Removes the splats a keep mask marks with 0 (undoable); the whole model goes if nothing would be left
    void removeSplats(SplatModel* model, const std::vector<uint8_t>& keep, const QString& noneMessage);
    void deleteColorSelection();                                  // removes the splats the colour picker selected
    void commitColorSelectionMove(const glm::mat4& deltaWorld);   // finished gizmo drag on the colour picker selection
    void cancelCropBox();   // hides the crop box without removing anything
    void confirmCropRegion(); // contents mode: locks the splats inside the box as the selection, or releases it
    void commitCropBoxEdit(const glm::mat4& before, const glm::mat4& after); //Finished box drag, moves box and the splats inside it in contents mode
    void toggleModelHidden(int index);
    void setRenderMode(int mode); // SplatRenderer::RenderMode as int
    // Asks for export options and a file name, then writes the selected
    // model (or the whole scene) on a worker thread.
    void exportModels();

    // ---- scene files (.gscene, see scene/SceneFile.h) ----
    // Writes the whole scene on a worker thread. Asks for a file name when
    // saveAs is set or the scene has not been saved yet.
    void saveScene(bool saveAs);
    // Asks for a .gscene and opens it (see openScenePath).
    void openScene();
    // Reads the scene on a worker thread, then replaces the current scene
    // with it (after asking, if the current scene has models).
    void openScenePath(const QString& path);
    // Empties the scene (after asking) and forgets the scene file.
    void newScene();
    // Removes every model and clears the undo history and crop box.
    void clearScene();
    // Asks before the current models are replaced; true when it's fine to go ahead.
    bool confirmReplaceScene(const QString& action);
    void updateWindowTitle(); // "<scene name> - Genesis Alpha Build"

    //Toggles developer mode
    void toggleDevMode();
    //Refreshes the dev mode menu text to match m_devMode
    void updateDevModeAction();

    //Marks the scene as having (or not having) changes since the last save, and appends * to the Save text
    void setSceneModified(bool dirty);

    //Stress tests run on the GUI thread, so input is blocked from begin to end
    //Only the stress test panel stays usable, and its Stop button if the run can be stopped
    void beginStressRun(bool stoppable);
    void endStressRun();
    //Runs every stress test in order, stopping early if Stop is pressed (checked between tests)
    //onCurrent leaves out Load and tests the selected model instead of a new sphere
    void runAllStressTests(bool onCurrent);
    // ---- generating a model (on this PC, no server) ----
    // Asks what to build (GenerateModelDialog) and starts LocalReconstruction.
    void showGenerateDialog();
    void onBuildStatus(const JobStatus& status);
    void onBuildFinished(const QString& plyPath, const QString& error);
    void cancelBuild();
    void setBuildBusy(bool busy);
    void refreshBuildLabel(); // m_buildText plus the elapsed time
    // Converts a newly built model (plyPath) to .obj next to it, on a worker thread. If
    // followUp.importIntoScene, the splats it read are then imported too (one read of the .ply).
    void saveGeneratedObj(const QString& plyPath, const GenerationFollowUp& followUp);

    // Rebuilds the outliner/inspector from the renderer and updates which
    // scene actions are enabled.
    void refreshScenePanels();
    void setImportBusy(const QString& fileName); // empty = idle

    // ---- recent files ----
    void addRecentFile(const QString& path);
    void rebuildRecentMenu();

    // ---- account ----
    // Opens the sign-in dialog for the web app account.
    void showSignIn();
    void updateAccountActions();

    // ---- help ----
    void showControls();
    void showAbout();

    Viewport* m_viewport = nullptr;

    //Undo history, edits pushed as QUndoCommands (in EditCommands.h)
    QUndoStack m_undo;
    QAction* m_undoAction = nullptr;
    QAction* m_redoAction = nullptr;

    //Panels (owned by their docks).
    OutlinerPanel* m_outliner = nullptr;
    InspectorPanel* m_inspector = nullptr;
    AssetBrowserPanel* m_assets = nullptr;
    ConsolePanel* m_console = nullptr;
    RemoteModelsPanel* m_remoteModels = nullptr;
    StressTestPanel* m_stressTestPanel = nullptr; //Dev mode only, its dock is shown/hidden by updateDevModeAction
    QList<QDockWidget*> m_docks;
    QToolBar* m_toolBar = nullptr;

    //Actions.
    QAction* m_importAction = nullptr;
    QAction* m_exportAction = nullptr;
    QAction* m_newSceneAction = nullptr;
    QAction* m_openSceneAction = nullptr;
    QAction* m_saveSceneAction = nullptr;
    QAction* m_saveSceneAsAction = nullptr;
    QAction* m_generateAction = nullptr;
    QAction* m_exitAction = nullptr;
    QAction* m_renameAction = nullptr;
    QAction* m_deleteAction = nullptr;
    QAction* m_deselectAction = nullptr;
    QAction* m_toggleVisibilityAction = nullptr;
    QAction* m_resetPositionAction = nullptr;
    QAction* m_snapToGridAction = nullptr;
    QAction* m_addCropBoxAction = nullptr;
    QAction* m_applyCropBoxAction = nullptr;
    QAction* m_cropInsideAction = nullptr;
    QAction* m_cropMoveContentsAction = nullptr;
    SplatModel* m_cropBoxModel = nullptr; //model the crop box was last fitted to, only compared never dereferenced
    QActionGroup* m_renderModeGroup = nullptr;
    QAction* m_pointCloudAction = nullptr;
    QAction* m_gaussianAction = nullptr;
    QAction* m_recenterCameraAction = nullptr;
    QAction* m_statsOverlayAction = nullptr;
    QAction* m_recordMetricsAction = nullptr;
    QAction* m_gridAction = nullptr;
    QAction* m_trimOnImportAction = nullptr;
    QAction* m_trimSettingsAction = nullptr;
    TrimData m_trimSettings;
    QAction* m_resetLayoutAction = nullptr;
    QMenu* m_recentMenu = nullptr;
    QMenu* m_windowMenu = nullptr;
    QAction* m_accountInfoAction = nullptr;
    QAction* m_signInAction = nullptr;
    QAction* m_signOutAction = nullptr;
    QAction* m_devModeAction = nullptr;

    // Connection to the web app's backend (accounts, uploaded models).
    BackendClient* m_backend = nullptr;

    // Status bar.
    QLabel* m_loadingLabel = nullptr;
    QProgressBar* m_loadingBar = nullptr;
    QLabel* m_sceneLabel = nullptr;
    QLabel* m_modeLabel = nullptr;
    QLabel* m_fpsLabel = nullptr;
    QElapsedTimer m_statsTimer;
    QLabel* m_buildLabel = nullptr;       // model build: phase, detail, elapsed time
    QProgressBar* m_buildBar = nullptr;
    QPushButton* m_buildCancel = nullptr;

    // Model build on this PC.
    LocalReconstruction* m_localBuild = nullptr;
    GenerationFollowUp m_buildFollowUp;
    QString m_buildName;
    QElapsedTimer m_buildClock;
    QString m_buildText;           // phase + detail, without the elapsed time
    QTimer* m_buildTick = nullptr; // redraws the elapsed time every second (COLMAP is quiet for minutes)

    // Import queue / worker.
    QStringList m_pendingImports;
    QPointer<QThread> m_loadThread;
    QPointer<QThread> m_exportThread;
    QPointer<QThread> m_copyThread; // saving a generated model's .obj copy
    QPointer<QThread> m_sceneThread; // saving or opening a .gscene

    QString m_scenePath;        // the open .gscene; empty until the scene is saved or opened
    QString m_pendingScenePath; // a scene asked for before the renderer existed

    QStringList m_recentFiles;
    QByteArray m_defaultLayout; // dock layout before restoring, for Reset Layout

    bool m_sceneModified = false;      //Changes since the scene was last saved, opened or cleared
    quint64 m_modifyCount = 0;      // bumped on every change, so a save can tell if edits arrived while it wrote
    size_t m_lastModelCount = 0;    // model count at the last refresh, to spot imports and deletes

    //Dev mode
    bool m_devMode = false;
    bool m_stressTestRunning = false; //Input outside the stress test panel is dropped while true
    bool m_stopStressTests = false;   //Set by Stop, Test All checks it between tests
};
