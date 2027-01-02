/*!************************************************************************
\file MainWindow.cpp
\author Ethan Ng Yong Le
\par DP email: n.ethanyongle@digipen.edu
\par Course: csd3401f26
\par Software Engineering Project 5
\date 01-10-2026
\brief
Implements MainWindow, the editor shell: builds the menus, toolbar, status
bar and dock panels around the Viewport; routes scene commands (import,
select, rename, delete, render mode) to the SplatRenderer and keeps the
panels in sync with it; wires the Account menu and My Models panel to
the backend; loads .ply files and saves/opens .gscene scenes on worker
threads so the UI stays responsive; and saves/restores the layout and
preferences via QSettings.
**************************************************************************/
#include "ui/Viewport.h"
#include "ui/MainWindow.h"

#include "net/BackendClient.h"
#include "pipeline/LocalReconstruction.h"
#include "scene/SceneFile.h"
#include "splat/CropBox.h"
#include "splat/SplatExporter.h"
#include "splat/SplatGenerator.h"
#include "splat/SplatLoader.h"
#include "splat/SplatRenderer.h"
#include "splat/SplatTrimmer.h"
#include "ui/AssetBrowserPanel.h"
#include "ui/ConsolePanel.h"
#include "ui/EditCommands.h"
#include "ui/ExportDialog.h"
#include "ui/InspectorPanel.h"
#include "ui/LoginDialog.h"
#include "ui/OutlinerPanel.h"
#include "ui/RemoteModelsPanel.h"
#include "ui/TrimDialog.h"
#include "ui/StressTestPanel.h"
#include "Manager/StressTestRunner.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QHash>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
#include <QThread>
#include <QTimer>
#include <QToolBar>
#include <QUrl>

#include <algorithm>
#include <functional>

#include <memory>
#include <utility>

namespace {
    // Status bar stats refresh interval, so the FPS readout is legible.
    constexpr qint64 kStatsRefreshMs = 250;

    // How long transient status bar messages stay up.
    constexpr int kStatusMessageMs = 5000;

    constexpr int kMaxRecentFiles = 8;

    // Bump when docks are added/removed/renamed so a stale saved layout is
    // ignored instead of restoring a broken arrangement.
    constexpr int kLayoutVersion = 2;

    const QString kAppTitle = QStringLiteral("Genesis Alpha Build");

    // QSettings keys.
    const QString kGeometryKey = QStringLiteral("window/geometry");
    const QString kLayoutKey = QStringLiteral("window/layout");
    const QString kAssetFolderKey = QStringLiteral("assets/folder");
    const QString kRecentFilesKey = QStringLiteral("files/recent");
    const QString kRenderModeKey = QStringLiteral("view/renderMode");
    const QString kStatsOverlayKey = QStringLiteral("view/statsOverlay");
    const QString kGridKey = QStringLiteral("view/grid");
    const QString kSnapToGridKey = QStringLiteral("edit/snapToGrid");
    const QString kTrimOnImportKey = QStringLiteral("files/trimOnImport");
    const QString kTrimAlphaKey = QStringLiteral("trim/minAlpha");
    const QString kTrimCropKey = QStringLiteral("trim/cropPct");
    const QString kTrimDivisionsKey = QStringLiteral("trim/voxelDivisions");
    const QString kTrimMinPerVoxelKey = QStringLiteral("trim/minPerVoxel");
    const QString kExportFolderKey = QStringLiteral("files/exportFolder");
    const QString kSceneFolderKey = QStringLiteral("files/sceneFolder");

    const QString kSceneFilter = QStringLiteral("Genesis scene (*.gscene)");

    bool IsPlyFile(const QString& path) {
        return path.endsWith(".ply", Qt::CaseInsensitive);
    }

    QString RenderModeName(SplatRenderer::RenderMode mode) {
        return mode == SplatRenderer::RenderMode::GaussianSplat ? "Gaussian Splat" : "Point Cloud";
    }

    // The web app's step names (PHASE_LABELS in Processing.jsx) for a model build's phases.
    QString BuildPhaseLabel(const QString& phase) {
        static const QHash<QString, QString> labels = {
            { "upload", "Preparing" },
            { "extract", "Extracting frames" },
            { "masking", "Removing background" },
            { "colmap-features", "Analyzing photos" },
            { "colmap-matching", "Matching photos" },
            { "colmap-mapping", "Recovering camera positions" },
            { "training", "Training 3D model" },
            { "crop", "Keeping the main object" },
            { "normalize", "Finalizing model" },
            { "done", "Done" },
        };
        return labels.value(phase, phase.isEmpty() ? QStringLiteral("Starting") : phase);
    }

    // "0:42" or "12:05".
    QString ElapsedText(qint64 ms) {
        const qint64 seconds = ms / 1000;
        return QString("%1:%2").arg(seconds / 60).arg(seconds % 60, 2, 10, QChar('0'));
    }
}

MainWindow::MainWindow() {
    setWindowTitle(kAppTitle);
    resize(1440, 860);
    setAcceptDrops(true);
    setDockOptions(AnimatedDocks | AllowNestedDocks | AllowTabbedDocks | GroupedDragging);
    setTabPosition(Qt::AllDockWidgetAreas, QTabWidget::North);

    // The console goes first so it captures output from everything built after it.
    m_console = new ConsolePanel(this);

    m_backend = new BackendClient(this);

    // Builds new models on this PC (COLMAP + Brush); needs no server or sign-in.
    m_localBuild = new LocalReconstruction(this);
    connect(m_localBuild, &LocalReconstruction::statusChanged, this, &MainWindow::onBuildStatus);
    connect(m_localBuild, &LocalReconstruction::finished, this, &MainWindow::onBuildFinished);
    m_buildTick = new QTimer(this);
    m_buildTick->setInterval(1000);
    connect(m_buildTick, &QTimer::timeout, this, &MainWindow::refreshBuildLabel);

    m_viewport = new Viewport(this);
    setCentralWidget(m_viewport);

    createActions();
    createMenus();
    createToolBar();
    createDocks();
    createStatusBar();

    m_defaultLayout = saveState(kLayoutVersion);
    restoreSettings();
    updateDevModeAction(); //restoreState can bring back a saved dock visibility, so re-apply dev mode

    //A finished gizmo drag is one undo step
    m_viewport->onTransformEdited = [this](SplatModel* model, const glm::mat4& before, const glm::mat4& after) {
        m_undo.push(new MoveModelCommand(model, before, after));
    };
    m_viewport->onCropBoxEdited = [this](const glm::mat4& before, const glm::mat4& after) {
        commitCropBoxEdit(before, after);
    };
    m_viewport->onColorSelectionMoved = [this](const glm::mat4& deltaWorld) {
        commitColorSelectionMove(deltaWorld);
    };
    //A colour picker click is one undo step
    m_viewport->onColorSelectionEdited = [this](int modelIndex, const std::vector<uint32_t>& before,
                                                const std::vector<uint32_t>& after) {
        m_undo.push(new SelectSplatsCommand(m_viewport->renderer(), modelIndex, before, after));
    };
    // Runs inside paintGL, so the results box is shown on the next event loop pass instead.
    m_viewport->metrics().onRecordingFinished = [this](const FrameMetrics::RecordingSummary& summary) {
        QTimer::singleShot(0, this, [this, summary] { showRecordingSummary(summary); });
    };

    // The renderer only exists once the GL context does (first show).
    m_viewport->onInitialized = [this] {
        setRenderMode(m_gaussianAction->isChecked()
                          ? static_cast<int>(SplatRenderer::RenderMode::GaussianSplat)
                          : static_cast<int>(SplatRenderer::RenderMode::PointCloud));
        m_viewport->setShowImGuiStats(m_statsOverlayAction->isChecked() && m_devMode);
        m_viewport->setShowGrid(m_gridAction->isChecked());
        refreshScenePanels();
        startNextImport(); // anything queued before the renderer existed
        if (!m_pendingScenePath.isEmpty()) {
            openScenePath(std::exchange(m_pendingScenePath, QString()));
        }
        qInfo("Renderer ready. Import a .ply to get started.");
    };

    m_statsTimer.start();
    m_viewport->onStats = [this](float fps, std::size_t splatCount) {
        // Picks up arrow-key nudges made in the viewport. Cheap, so every frame.
        m_inspector->syncFromModel();

        //Shortcuts and menus also change the crop box, so the inspector buttons follow its real state
        const CropBox& cropBox = m_viewport->cropBox();
        const SplatRenderer* cropRenderer = m_viewport->renderer();
        m_inspector->setCropState(cropBox.active, cropBox.moveContents, cropBox.removeInside,
                                  cropRenderer && cropRenderer->HasSelection());
        m_inspector->setSelectedSplatCount(cropRenderer ? cropRenderer->Selection().size() : 0);

        //The colour picker can also be switched with T, so the Color Selector section follows its real state
        InspectorPanel::ColorSelectorState colorState;
        colorState.pickActive = m_viewport->colorPickActive();
        colorState.boxLimited = cropBox.active;
        SplatRenderer* colorRenderer = m_viewport->renderer();
        if (colorRenderer && colorRenderer->HasSelection() && colorRenderer->SelectionModel() == colorRenderer->GetSelectedModel()) {
            colorState.selected = colorRenderer->Selection().size();
            colorState.total = colorRenderer->GetSplatCount(colorRenderer->SelectionModel());
            colorState.hasColor = m_viewport->pickedColor(colorState.color);
        }
        m_inspector->setColorSelectorState(colorState);

        if (m_statsTimer.elapsed() < kStatsRefreshMs) {
            return;
        }
        m_statsTimer.restart();
        const SplatRenderer* renderer = m_viewport->renderer();
        m_fpsLabel->setText(QString("%1 FPS").arg(fps, 0, 'f', 1));
        m_sceneLabel->setText(QString("%1 model%2  |  %3 splats")
                                  .arg(renderer->ModelCount())
                                  .arg(renderer->ModelCount() == 1 ? "" : "s")
                                  .arg(QLocale().toString(static_cast<qulonglong>(splatCount))));
    };

    // Resume a remembered web app session (quietly does nothing without one).
    connect(m_backend, &BackendClient::sessionChanged, this, [this] { updateAccountActions(); });
    updateAccountActions();
    m_backend->restoreSession();

    m_viewport->setFocus();
}

MainWindow::~MainWindow() {
    // Never destroy a running QThread: wait for an in-flight import or export to finish.
    for (QThread* thread : { m_loadThread.data(), m_exportThread.data(), m_copyThread.data(), m_sceneThread.data() }) {
        if (thread) {
            thread->wait();
            delete thread;
        }
    }
}

// ===========================================================================
// Construction
// ===========================================================================

void MainWindow::createActions() {
    QStyle* s = style();

    m_importAction = new QAction(s->standardIcon(QStyle::SP_DialogOpenButton), "&Import Splat...", this);
    m_importAction->setShortcut(QKeySequence::Open);
    m_importAction->setStatusTip("Load a Gaussian-splat .ply file into the scene");
    connect(m_importAction, &QAction::triggered, this, [this] {
        const QStringList paths = QFileDialog::getOpenFileNames(
            this, "Import Gaussian Splat", m_assets ? m_assets->folder() : QString(),
            "Gaussian splat (*.ply);;All files (*.*)");
        for (const QString& path : paths) {
            importSplat(path);
        }
    });

    m_exportAction = new QAction(s->standardIcon(QStyle::SP_ArrowRight), "&Export...", this);
    m_exportAction->setShortcut(QKeySequence("Ctrl+E"));
    m_exportAction->setStatusTip("Convert the selected model or the whole scene to .glb, .obj, .ply, .stl or .splat");
    m_exportAction->setEnabled(false); // until a model is loaded
    connect(m_exportAction, &QAction::triggered, this, [this] { exportModels(); });

    m_newSceneAction = new QAction(s->standardIcon(QStyle::SP_FileIcon), "&New Scene", this);
    m_newSceneAction->setShortcut(QKeySequence::New);
    m_newSceneAction->setStatusTip("Remove every model and start a new, unsaved scene");
    connect(m_newSceneAction, &QAction::triggered, this, [this] { newScene(); });

    m_openSceneAction = new QAction(s->standardIcon(QStyle::SP_DirOpenIcon), "Open &Scene...", this);
    m_openSceneAction->setShortcut(QKeySequence("Ctrl+Shift+O"));
    m_openSceneAction->setStatusTip("Open a saved scene (.gscene), replacing the current one");
    connect(m_openSceneAction, &QAction::triggered, this, [this] { openScene(); });

    m_saveSceneAction = new QAction(s->standardIcon(QStyle::SP_DialogSaveButton), "&Save Scene", this);
    m_saveSceneAction->setShortcut(QKeySequence::Save);
    m_saveSceneAction->setStatusTip("Save every model with its position, trim and visibility to a .gscene file");
    m_saveSceneAction->setEnabled(false); // until a model is loaded
    connect(m_saveSceneAction, &QAction::triggered, this, [this] { saveScene(false); });

    m_saveSceneAsAction = new QAction("Save Scene &As...", this);
    m_saveSceneAsAction->setShortcut(QKeySequence("Ctrl+Shift+S"));
    m_saveSceneAsAction->setStatusTip("Save the scene to a new .gscene file");
    m_saveSceneAsAction->setEnabled(false);
    connect(m_saveSceneAsAction, &QAction::triggered, this, [this] { saveScene(true); });

    m_generateAction = new QAction(s->standardIcon(QStyle::SP_ArrowUp), "&Generate Model...", this);
    m_generateAction->setShortcut(QKeySequence("Ctrl+G"));
    m_generateAction->setStatusTip("Build a new model from photos or a video on this PC (no server needed), "
                                   "save it as .ply (and optionally .obj) and import it");
    connect(m_generateAction, &QAction::triggered, this, [this] { showGenerateDialog(); });

    m_exitAction = new QAction("E&xit", this);
    m_exitAction->setShortcut(QKeySequence("Ctrl+Q"));
    connect(m_exitAction, &QAction::triggered, this, &QWidget::close);

    m_renameAction = new QAction("&Rename", this);
    m_renameAction->setShortcut(QKeySequence("F2"));
    connect(m_renameAction, &QAction::triggered, this, [this] {
        if (QDockWidget* dock = qobject_cast<QDockWidget*>(m_outliner->parentWidget())) {
            dock->show();
            dock->raise();
        }
        m_outliner->editSelectedName();
    });

    m_deleteAction = new QAction(s->standardIcon(QStyle::SP_TrashIcon), "&Delete", this);
    //Two different keys, each listed once: the same key twice makes Qt report an ambiguous shortcut and the action never fires
    m_deleteAction->setShortcuts({ QKeySequence(Qt::Key_Backspace), QKeySequence(Qt::Key_Delete) });
    m_deleteAction->setStatusTip("Remove the selected model from the scene (the file is not touched)");
    connect(m_deleteAction, &QAction::triggered, this, [this] {
        //With a crop box up, Delete/Backspace removes the splats in it rather than the whole model
        //Likewise for splats picked by colour
        if (m_viewport->cropBox().active) applyCropBox();
        else if (m_viewport->hasColorSelection()) deleteColorSelection();
        else deleteSelectedModel();
    });

    //Enable/Disable croping box
    m_addCropBoxAction = new QAction("Add &Crop Box", this);
    m_addCropBoxAction->setShortcut(QKeySequence("Ctrl+B"));
    m_addCropBoxAction->setStatusTip("Toggle a box around the selected model. Move, rotate and scale it, then press Delete or Enter to remove the splats inside");
    connect(m_addCropBoxAction, &QAction::triggered, this, [this] { toggleCropBox(); });

    m_applyCropBoxAction = new QAction("&Apply / Confirm Crop Box", this);
    m_applyCropBoxAction->setShortcut(QKeySequence(Qt::Key_Return));
    m_applyCropBoxAction->setShortcutContext(Qt::WidgetShortcut);
    m_applyCropBoxAction->setStatusTip("Removes the splats in the crop box. In contents mode, confirms the splats in the box as the selection to move (press again to release them)");
    m_viewport->addAction(m_applyCropBoxAction);
    connect(m_applyCropBoxAction, &QAction::triggered, this, [this] {
        if (m_viewport->cropBox().moveContents) confirmCropRegion();
        else applyCropBox();
    });

    m_cropInsideAction = new QAction("Crop Box Removes &Inside", this);
    m_cropInsideAction->setCheckable(true);
    m_cropInsideAction->setChecked(true);
    m_cropInsideAction->setStatusTip("Checked removes the splats inside the box, unchecked removes everything outside it");
    connect(m_cropInsideAction, &QAction::toggled, this, [this](bool on) { m_viewport->cropBox().removeInside = on; });

    m_cropMoveContentsAction = new QAction("Crop Box Moves &Contents", this);
    m_cropMoveContentsAction->setCheckable(true);
    m_cropMoveContentsAction->setShortcut(QKeySequence("Ctrl+Shift+B"));
    m_cropMoveContentsAction->setStatusTip("Checked: position the box, press Enter to confirm the splats inside it, then the gizmo moves, rotates and scales them. Unchecked edits the box itself");
    connect(m_cropMoveContentsAction, &QAction::toggled, this, [this](bool on) {
        m_viewport->cropBox().moveContents = on;
        //Leaving contents mode drops any confirmed selection
        if (!on && m_viewport->renderer()) m_viewport->renderer()->ClearSelection();
    });

    m_toggleVisibilityAction = new QAction("Hide/Show &Model", this);
    m_toggleVisibilityAction->setShortcut(QKeySequence("Ctrl+H"));
    m_toggleVisibilityAction->setStatusTip("Hide or show the selected model without removing it");
    connect(m_toggleVisibilityAction, &QAction::triggered, this, [this] {
        if (SplatRenderer* renderer = m_viewport->renderer()) {
            toggleModelHidden(renderer->GetSelectedModel());
        }
    });

    // Esc and Home act on the viewport only, so they never steal keys from
    // text fields or lists in the panels.
    m_deselectAction = new QAction("D&eselect", this);
    m_deselectAction->setShortcut(QKeySequence(Qt::Key_Escape));
    m_deselectAction->setShortcutContext(Qt::WidgetShortcut);
    m_viewport->addAction(m_deselectAction);
    connect(m_deselectAction, &QAction::triggered, this, [this] {
        //Esc closes the crop box first, a second press deselects
        if (m_viewport->cropBox().active) { cancelCropBox(); return; }
        //Then the splats picked by colour, before the model itself
        if (m_viewport->hasColorSelection()) { m_viewport->clearColorSelection(); return; }
        selectModel(-1);
        refreshScenePanels();
    });

    m_snapToGridAction = new QAction("Snap to &Grid", this);
    m_snapToGridAction->setCheckable(true);
    m_snapToGridAction->setStatusTip("Dragging the move gizmo snaps the position to the grid lines");
    connect(m_snapToGridAction, &QAction::toggled, this, [this](bool on) {
        m_viewport->setSnapToGrid(on);
        m_inspector->setSnapToGrid(on); //The inspector checkbox mirrors this action
    });

    m_resetPositionAction = new QAction("Reset &Position", this);
    connect(m_resetPositionAction, &QAction::triggered, this, [this] {
        SplatRenderer* renderer = m_viewport->renderer();
        SplatModel* model = renderer ? renderer->GetModel(renderer->GetSelectedModel()) : nullptr;
        if (!model) return;
        glm::mat4 transform = model->GetTransform();
        transform[3] = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        if (transform != model->GetTransform()) {
            m_undo.push(new MoveModelCommand(model, model->GetTransform(), transform));
        }
    });

    // Text follows the top command ("Undo Move Cube"); disabled when the stack is empty.
    m_undoAction = m_undo.createUndoAction(this, "&Undo");
    m_undoAction->setShortcut(QKeySequence::Undo);
    m_redoAction = m_undo.createRedoAction(this, "&Redo");
    m_redoAction->setShortcut(QKeySequence::Redo);

    //Qt's Singal and shot system, this makes it so that the pannel is refreshed on an undo
    //m_undo is sender
    //QUndoStack::indexChanged is the signal thats emmited if the undo stack pos moves
    //this is reciever
    connect(&m_undo, &QUndoStack::indexChanged, this, [this] {
        setSceneModified(true); //Every edit, undo and redo is a change since the last save
        //0ms delay -> run on next event loop
        //this -> reciever
        QTimer::singleShot(0, this, [this] { 
            //Refesh pannel
            refreshScenePanels();
            });
    });

    m_renderModeGroup = new QActionGroup(this);
    m_renderModeGroup->setExclusive(true);
    m_pointCloudAction = new QAction("&Point Cloud", m_renderModeGroup);
    m_pointCloudAction->setCheckable(true);
    m_pointCloudAction->setShortcut(QKeySequence("Ctrl+1"));
    m_pointCloudAction->setStatusTip("Draw each splat as a flat round point (fast)");
    m_gaussianAction = new QAction("&Gaussian Splat", m_renderModeGroup);
    m_gaussianAction->setCheckable(true);
    m_gaussianAction->setShortcut(QKeySequence("Ctrl+2"));
    m_gaussianAction->setStatusTip("Draw oriented, depth-sorted Gaussian ellipses (accurate)");
    m_pointCloudAction->setChecked(true);
    connect(m_pointCloudAction, &QAction::triggered, this,
            [this] { setRenderMode(static_cast<int>(SplatRenderer::RenderMode::PointCloud)); });
    connect(m_gaussianAction, &QAction::triggered, this,
            [this] { setRenderMode(static_cast<int>(SplatRenderer::RenderMode::GaussianSplat)); });

    m_recenterCameraAction = new QAction(s->standardIcon(QStyle::SP_BrowserReload), "&Recenter Camera", this);
    m_recenterCameraAction->setShortcut(QKeySequence(Qt::Key_Home));
    m_recenterCameraAction->setShortcutContext(Qt::WidgetShortcut);
    m_recenterCameraAction->setStatusTip("Move the camera's pan target back to the origin");
    m_viewport->addAction(m_recenterCameraAction);
    connect(m_recenterCameraAction, &QAction::triggered, this, [this] { m_viewport->recenterCamera(); });

    m_statsOverlayAction = new QAction("Stats &Overlay", this);
    m_statsOverlayAction->setCheckable(true);
    m_statsOverlayAction->setChecked(true);
    m_statsOverlayAction->setStatusTip("Show the FPS / splat count overlay in the viewport");
    connect(m_statsOverlayAction, &QAction::toggled, this, [this](bool on) { m_viewport->setShowImGuiStats(on && m_devMode); });

    m_recordMetricsAction = new QAction("&Record Metrics", this);
    m_recordMetricsAction->setCheckable(true);
    m_recordMetricsAction->setShortcut(QKeySequence("Ctrl+Shift+R"));
    m_recordMetricsAction->setStatusTip("Record frame rate, frame drops and splat count until stopped, then show the average");
    connect(m_recordMetricsAction, &QAction::toggled, this, [this](bool on) { setMetricsRecording(on); });
    m_gridAction = new QAction("Show &Grid", this);
    m_gridAction->setCheckable(true);
    m_gridAction->setChecked(true);
    m_gridAction->setShortcut(QKeySequence("Ctrl+Shift+G"));
    m_gridAction->setStatusTip("Show the ground grid, world axes and coordinate labels in the viewport");
    connect(m_gridAction, &QAction::toggled, this, [this](bool on) { m_viewport->setShowGrid(on); });

    m_trimOnImportAction = new QAction("&Trim Splats on Import", this);
    m_trimOnImportAction->setCheckable(true);
    m_trimOnImportAction->setChecked(true);
    m_trimOnImportAction->setStatusTip("Remove faint, stray and out-of-range splats when importing. "
                                       "Uncheck to import the original data untouched.");

    m_accountInfoAction = new QAction(this);
    m_accountInfoAction->setEnabled(false); // a label, not a command

    m_signInAction = new QAction("Sign &In...", this);
    m_signInAction->setStatusTip("Sign in with your web app account to open the models you uploaded");
    connect(m_signInAction, &QAction::triggered, this, [this] { showSignIn(); });

    m_signOutAction = new QAction("Sign &Out", this);
    m_signOutAction->setStatusTip("Sign out and delete this account's downloaded models from this PC");
    connect(m_signOutAction, &QAction::triggered, this, [this] { m_backend->signOut(); });

    m_trimSettingsAction = new QAction("Trim &Settings...", this);
    m_trimSettingsAction->setStatusTip("Edit the default splat trim values used for new imports");
    connect(m_trimSettingsAction, &QAction::triggered, this, [this] { showTrimDialog(); });

    m_devModeAction = new QAction(this);
    m_devModeAction->setStatusTip("Click to toggle developer mode, which shows the developer-only tabs");
    m_devModeAction->setCheckable(true); //Creates a checkbox
    m_devModeAction->setChecked(m_devMode); //Sets checkbox state
    updateDevModeAction(); //Sets the initial text from m_devMode
    connect(m_devModeAction, &QAction::triggered, this, [this] { toggleDevMode(); });

    m_resetLayoutAction = new QAction("&Reset Layout", this);
    connect(m_resetLayoutAction, &QAction::triggered, this, [this] {
        restoreState(m_defaultLayout, kLayoutVersion);
        updateDevModeAction(); //The default layout was saved with the dev dock visible, so re-apply dev mode
    });
}

void MainWindow::createMenus() {
    QMenu* fileMenu = menuBar()->addMenu("&File");
    fileMenu->addAction(m_newSceneAction);
    fileMenu->addAction(m_openSceneAction);
    fileMenu->addAction(m_saveSceneAction);
    fileMenu->addAction(m_saveSceneAsAction);
    fileMenu->addSeparator();
    fileMenu->addAction(m_importAction);
    fileMenu->addAction(m_trimOnImportAction);
    m_recentMenu = fileMenu->addMenu("Open &Recent");
    fileMenu->addAction(m_generateAction);
    fileMenu->addSeparator();
    fileMenu->addAction(m_exportAction);
    fileMenu->addSeparator();
    fileMenu->addAction(m_exitAction);

    QMenu* editMenu = menuBar()->addMenu("&Edit");
    editMenu->addAction(m_undoAction);
    editMenu->addAction(m_redoAction);
    editMenu->addSeparator();
    editMenu->addAction(m_renameAction);
    editMenu->addAction(m_deleteAction);
    editMenu->addAction(m_toggleVisibilityAction);
    editMenu->addSeparator();
    editMenu->addAction(m_resetPositionAction);
    editMenu->addAction(m_snapToGridAction);
    editMenu->addAction(m_deselectAction);
    editMenu->addSeparator();
    editMenu->addAction(m_addCropBoxAction);
    editMenu->addAction(m_applyCropBoxAction);
    editMenu->addAction(m_cropInsideAction);
    editMenu->addAction(m_cropMoveContentsAction);
    editMenu->addSeparator();
    editMenu->addAction(m_trimSettingsAction);
    editMenu->addSeparator();
    editMenu->addAction(m_devModeAction);

    QMenu* viewMenu = menuBar()->addMenu("&View");
    QMenu* renderModeMenu = viewMenu->addMenu("Render &Mode");
    renderModeMenu->addAction(m_pointCloudAction);
    renderModeMenu->addAction(m_gaussianAction);
    viewMenu->addSeparator();
    viewMenu->addAction(m_recenterCameraAction);
    viewMenu->addAction(m_statsOverlayAction);
    viewMenu->addAction(m_recordMetricsAction);
    viewMenu->addAction(m_gridAction);

    QMenu* accountMenu = menuBar()->addMenu("&Account");
    accountMenu->addAction(m_accountInfoAction);
    accountMenu->addSeparator();
    accountMenu->addAction(m_signInAction);
    accountMenu->addAction(m_signOutAction);

    // Filled in createDocks() once the docks exist.
    m_windowMenu = menuBar()->addMenu("&Window");

    QMenu* helpMenu = menuBar()->addMenu("&Help");
    helpMenu->addAction("&Controls", QKeySequence::HelpContents, this, [this] { showControls(); });
    helpMenu->addSeparator();
    helpMenu->addAction("&About Genesis Alpha Build", this, [this] { showAbout(); });
    helpMenu->addAction("About &Qt", qApp, &QApplication::aboutQt);
}

void MainWindow::createToolBar() {
    m_toolBar = addToolBar("Main Toolbar");
    m_toolBar->setObjectName("MainToolBar");
    m_toolBar->setMovable(false);
    m_toolBar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);

    m_toolBar->addAction(m_saveSceneAction);
    m_toolBar->addSeparator();
    m_toolBar->addAction(m_importAction);
    m_toolBar->addAction(m_generateAction);
    m_toolBar->addAction(m_exportAction);
    m_toolBar->addSeparator();

    auto* modeLabel = new QLabel("  Render: ", m_toolBar);
    modeLabel->setObjectName("PanelHint");
    m_toolBar->addWidget(modeLabel);
    m_toolBar->addAction(m_pointCloudAction);
    m_toolBar->addAction(m_gaussianAction);
    m_toolBar->addSeparator();

    m_toolBar->addAction(m_recenterCameraAction);
    m_toolBar->addAction(m_statsOverlayAction);
    m_toolBar->addAction(m_recordMetricsAction);
    m_toolBar->addAction(m_gridAction);
    m_toolBar->addSeparator();
    m_toolBar->addAction(m_deleteAction);
}

QDockWidget* MainWindow::addPanelDock(const QString& title, const QString& objectName,
                                      QWidget* panel, Qt::DockWidgetArea area) {
    auto* dock = new QDockWidget(title, this);
    dock->setObjectName(objectName); // required by saveState/restoreState
    dock->setWidget(panel);
    addDockWidget(area, dock);
    m_docks.append(dock);
    return dock;
}

void MainWindow::createDocks() {
    // Side panels run the full window height; the bottom area sits under the viewport.
    setCorner(Qt::TopLeftCorner, Qt::LeftDockWidgetArea);
    setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
    setCorner(Qt::TopRightCorner, Qt::RightDockWidgetArea);
    setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);

    m_outliner = new OutlinerPanel(this);
    QDockWidget* sceneDock = addPanelDock("Scene", "SceneDock", m_outliner, Qt::LeftDockWidgetArea);

    m_inspector = new InspectorPanel(this);
    QDockWidget* inspectorDock = addPanelDock("Inspector", "InspectorDock", m_inspector, Qt::RightDockWidgetArea);

    m_assets = new AssetBrowserPanel(this);
    QDockWidget* assetsDock = addPanelDock("Assets", "AssetsDock", m_assets, Qt::BottomDockWidgetArea);

    m_remoteModels = new RemoteModelsPanel(m_backend, this);
    QDockWidget* modelsDock = addPanelDock("My Models", "MyModelsDock", m_remoteModels, Qt::BottomDockWidgetArea);

    QDockWidget* consoleDock = addPanelDock("Console", "ConsoleDock", m_console, Qt::BottomDockWidgetArea);

    m_stressTestPanel = new StressTestPanel(this);
    QDockWidget* stressTestDock = addPanelDock("Stress Test", "StressTestDock", m_stressTestPanel, Qt::BottomDockWidgetArea);
    //Lamda function to runner 1 stress test, type is inputted a input variable
    //Shows its results in the panel
    //The test runs on the GUI thread, so the UI freezes
    //Input is blocked for the whole run so clicks made meanwhile are ignored
    auto runStressTest = [this](const QString& name, std::function<std::vector<StressResult>(StressTestRunner&)> test)
    {
        beginStressRun(false);

        StressTestRunner runner(m_viewport);
        //Shows the exact step that is running, not only the test. repaint() draws the status bar right now,
        //the test keeps the GUI thread busy so a normal update would only show once the test is over
        //Events are not processed here, that could draw viewport frames in the middle of a test and disturb its timings
        runner.onStep = [this, name](const QString& step) {
            statusBar()->showMessage(QString("%1: %2...").arg(name, step));
            statusBar()->repaint();
        };
        const std::vector<StressResult> results = test(runner);
        if (results.empty())
        {
            statusBar()->showMessage(QString("%1 skipped: the renderer is not ready, the scene is full, no model is selected, or the test file could not be saved or read (see the Console).").arg(name), kStatusMessageMs);
        }
        else
        {
            const int failedBefore = m_stressTestPanel->FailedCount();
            m_stressTestPanel->AddResults(results, name);
            const int failedNow = m_stressTestPanel->FailedCount() - failedBefore;
            if (failedNow > 0)
            {
                //The panel already shows a red banner, this puts it in the status bar and the Console as well
                const QString warning = QString("%1: %2 step(s) failed. See the red rows in the Stress Test panel.").arg(name).arg(failedNow);
                qWarning("%s", qPrintable(warning));
                statusBar()->showMessage(warning, kStatusMessageMs);
            }
            else
            {
                //Replaces the last step message, which would otherwise stay on screen
                statusBar()->showMessage(QString("%1 finished.").arg(name), kStatusMessageMs);
            }
        }

        endStressRun();
        return !results.empty();
    };

    //Link the tests to the stress test panel
    connect(m_stressTestPanel, &StressTestPanel::loadTestRequested, this, [this, runStressTest] {
        const size_t count = m_stressTestPanel->SplatCount(); //From the spin box in the panel
        const bool ran = runStressTest("Load test", [count](StressTestRunner& runner) {
            return runner.TestLoad(count);
        });
        if (ran)
        {
            //Same as an import, the new sphere becomes the selected model
            SplatRenderer* renderer = m_viewport->renderer();
            selectModel(static_cast<int>(renderer->ModelCount()) - 1);
            refreshScenePanels();
        }
    });
    connect(m_stressTestPanel, &StressTestPanel::selectTestRequested, this, [runStressTest] {
        runStressTest("Select test", [](StressTestRunner& runner) { return runner.TestSelect(); });
    });
    connect(m_stressTestPanel, &StressTestPanel::moveTestRequested, this, [runStressTest] {
        runStressTest("Move test", [](StressTestRunner& runner) { return runner.TestMove(); });
    });
    connect(m_stressTestPanel, &StressTestPanel::exportTestRequested, this, [runStressTest] {
        runStressTest("Export test", [](StressTestRunner& runner) { return runner.TestExport(); });
    });
    connect(m_stressTestPanel, &StressTestPanel::trimTestRequested, this, [runStressTest] {
        runStressTest("Trim test", [](StressTestRunner& runner) { return runner.TestTrim(); });
    });
    connect(m_stressTestPanel, &StressTestPanel::testAllRequested, this, [this] { runAllStressTests(false); });
    connect(m_stressTestPanel, &StressTestPanel::testAllCurrentRequested, this, [this] { runAllStressTests(true); });
    connect(m_stressTestPanel, &StressTestPanel::stopRequested, this, [this] { m_stopStressTests = true; });
    connect(m_stressTestPanel, &StressTestPanel::undoRedoTestRequested, this, [runStressTest] {
        runStressTest("Undo/redo test", [](StressTestRunner& runner) { return runner.TestUndoRedo(); });
    });
    connect(m_stressTestPanel, &StressTestPanel::deleteTestRequested, this, [this, runStressTest] {
        const bool ran = runStressTest("Delete test", [](StressTestRunner& runner) { return runner.TestDelete(); });
        if (ran)
        {
            //The test briefly added and removed a model, make sure the panels still match the scene
            refreshScenePanels();
        }
    });

    tabifyDockWidget(assetsDock, modelsDock);
    tabifyDockWidget(modelsDock, consoleDock);
    tabifyDockWidget(consoleDock, stressTestDock);
    assetsDock->raise();

    resizeDocks({ sceneDock, inspectorDock }, { 260, 300 }, Qt::Horizontal);
    resizeDocks({ assetsDock }, { 230 }, Qt::Vertical);

    // Window menu: a show/hide toggle per panel, plus layout reset.
    for (QDockWidget* dock : m_docks) {
        m_windowMenu->addAction(dock->toggleViewAction());
    }
    m_windowMenu->addSeparator();
    m_windowMenu->addAction(m_toolBar->toggleViewAction());
    m_windowMenu->addSeparator();
    m_windowMenu->addAction(m_resetLayoutAction);

    // Panel -> scene commands.
    connect(m_assets, &AssetBrowserPanel::importRequested, this, &MainWindow::importSplat);
    connect(m_remoteModels, &RemoteModelsPanel::importRequested, this, &MainWindow::importSplat);
    connect(m_remoteModels, &RemoteModelsPanel::signInRequested, this, [this] { showSignIn(); });
    connect(m_outliner, &OutlinerPanel::selectionChanged, this, &MainWindow::selectModel);
    connect(m_outliner, &OutlinerPanel::renameRequested, this, &MainWindow::renameModel);
    connect(m_outliner, &OutlinerPanel::deleteRequested, this, [this](int index) {
        selectModel(index);
        deleteSelectedModel();
    });
    connect(m_outliner, &OutlinerPanel::toggleHiddenRequested, this, &MainWindow::toggleModelHidden);
    connect(m_outliner, &OutlinerPanel::exportRequested, this, [this](int index) {
        selectModel(index);
        exportModels();
    });
    connect(m_inspector, &InspectorPanel::trimApplyRequested, this, &MainWindow::applyModelTrim);
    connect(m_inspector, &InspectorPanel::untrimRequested, this, &MainWindow::untrimModel);
    //Position fields and Reset Position are undo steps like the gizmo and nudges
    connect(m_inspector, &InspectorPanel::transformEdited, this,
            [this](SplatModel* model, const glm::mat4& before, const glm::mat4& after) {
        m_undo.push(new MoveModelCommand(model, before, after));
    });
    connect(m_inspector, &InspectorPanel::resetPositionRequested, m_resetPositionAction, &QAction::trigger);
    connect(m_inspector, &InspectorPanel::snapToGridToggled, m_snapToGridAction, &QAction::setChecked);
    connect(m_inspector, &InspectorPanel::transformFieldEdited, this,
            [this](SplatModel* model, const glm::mat4& before, const glm::mat4& after) {
        m_undo.push(new MoveModelCommand(model, before, after, nullptr, true));
    });
    connect(m_inspector, &InspectorPanel::cropBoxToggled, this, [this](bool) { toggleCropBox(); });
    //Go through the menu actions so the menu checkmarks and the viewport stay in step with the buttons
    connect(m_inspector, &InspectorPanel::cropModeSelected, this, [this](int mode) {
        m_cropMoveContentsAction->setChecked(mode == InspectorPanel::CropMoveContents);
        if (mode != InspectorPanel::CropMoveContents) {
            m_cropInsideAction->setChecked(mode == InspectorPanel::CropRemoveInside);
        }
    });
    connect(m_inspector, &InspectorPanel::cropApplyRequested, this, [this] { m_applyCropBoxAction->trigger(); });
    connect(m_inspector, &InspectorPanel::colorPickToggled, this, [this](bool on) { m_viewport->SetColorPickActive(on); });
    connect(m_inspector, &InspectorPanel::colorToleranceChanged, this, [this](double tolerance) {
        m_viewport->setColorTolerance(static_cast<float>(tolerance));
    });
    connect(m_inspector, &InspectorPanel::colorNeighboursOnlyToggled, this, [this](bool on) { m_viewport->setNeighboursOnly(on); });
    connect(m_inspector, &InspectorPanel::colorSelectionClearRequested, this, [this] { m_viewport->clearColorSelection(); });
    connect(m_inspector, &InspectorPanel::nameChanged, this, [this](const QString& name) {
        if (SplatRenderer* renderer = m_viewport->renderer()) {
            renameModel(renderer->GetSelectedModel(), name);
        }
    });
}

void MainWindow::createStatusBar() {
    m_loadingLabel = new QLabel(this);
    m_loadingBar = new QProgressBar(this);
    m_loadingBar->setRange(0, 0); // indeterminate: happly gives no progress
    m_loadingBar->setMaximumWidth(140);
    m_loadingBar->setMaximumHeight(14);
    m_loadingBar->setTextVisible(false);
    m_sceneLabel = new QLabel("0 models", this);
    m_modeLabel = new QLabel(this);
    m_fpsLabel = new QLabel(this);
    m_fpsLabel->setMinimumWidth(70);

    m_buildLabel = new QLabel(this);
    m_buildBar = new QProgressBar(this);
    m_buildBar->setRange(0, 1000);
    m_buildBar->setMaximumWidth(140);
    m_buildBar->setMaximumHeight(14);
    m_buildBar->setTextVisible(false);
    m_buildCancel = new QPushButton("Cancel Build", this);
    m_buildCancel->setToolTip("Stop building the model; nothing is kept");
    connect(m_buildCancel, &QPushButton::clicked, this, [this] { cancelBuild(); });

    statusBar()->addPermanentWidget(m_buildLabel);
    statusBar()->addPermanentWidget(m_buildBar);
    statusBar()->addPermanentWidget(m_buildCancel);
    statusBar()->addPermanentWidget(m_loadingLabel);
    statusBar()->addPermanentWidget(m_loadingBar);
    statusBar()->addPermanentWidget(m_sceneLabel);
    statusBar()->addPermanentWidget(m_modeLabel);
    statusBar()->addPermanentWidget(m_fpsLabel);

    setImportBusy(QString());
    setBuildBusy(false);
    m_modeLabel->setText(RenderModeName(SplatRenderer::RenderMode::PointCloud));
}

// ===========================================================================
// Persistence
// ===========================================================================

void MainWindow::restoreSettings() {
    QSettings settings;
    restoreGeometry(settings.value(kGeometryKey).toByteArray());
    restoreState(settings.value(kLayoutKey).toByteArray(), kLayoutVersion);

    m_assets->setFolder(settings.value(kAssetFolderKey).toString());

    const bool gaussian = settings.value(kRenderModeKey).toInt() ==
                          static_cast<int>(SplatRenderer::RenderMode::GaussianSplat);
    (gaussian ? m_gaussianAction : m_pointCloudAction)->setChecked(true);
    m_statsOverlayAction->setChecked(settings.value(kStatsOverlayKey, true).toBool());
    m_gridAction->setChecked(settings.value(kGridKey, true).toBool());
    m_snapToGridAction->setChecked(settings.value(kSnapToGridKey, false).toBool());
    m_trimOnImportAction->setChecked(settings.value(kTrimOnImportKey, true).toBool());
    m_trimSettings.minAlpha = settings.value(kTrimAlphaKey, m_trimSettings.minAlpha).toFloat();
    m_trimSettings.cropPct = settings.value(kTrimCropKey, m_trimSettings.cropPct).toFloat();
    m_trimSettings.voxelDivisions = settings.value(kTrimDivisionsKey, m_trimSettings.voxelDivisions).toInt();
    m_trimSettings.minPerVoxel = settings.value(kTrimMinPerVoxelKey, m_trimSettings.minPerVoxel).toInt();
    m_inspector->setDefaultTrim(m_trimSettings);

    m_recentFiles = settings.value(kRecentFilesKey).toStringList();
    rebuildRecentMenu();
}

void MainWindow::saveSettings() const {
    QSettings settings;
    settings.setValue(kGeometryKey, saveGeometry());
    settings.setValue(kLayoutKey, saveState(kLayoutVersion));
    settings.setValue(kAssetFolderKey, m_assets->folder());
    settings.setValue(kRenderModeKey, m_gaussianAction->isChecked()
                                          ? static_cast<int>(SplatRenderer::RenderMode::GaussianSplat)
                                          : static_cast<int>(SplatRenderer::RenderMode::PointCloud));
    settings.setValue(kStatsOverlayKey, m_statsOverlayAction->isChecked());
    settings.setValue(kGridKey, m_gridAction->isChecked());
    settings.setValue(kSnapToGridKey, m_snapToGridAction->isChecked());
    settings.setValue(kTrimOnImportKey, m_trimOnImportAction->isChecked());
    settings.setValue(kTrimAlphaKey, m_trimSettings.minAlpha);
    settings.setValue(kTrimCropKey, m_trimSettings.cropPct);
    settings.setValue(kTrimDivisionsKey, m_trimSettings.voxelDivisions);
    settings.setValue(kTrimMinPerVoxelKey, m_trimSettings.minPerVoxel);
    settings.setValue(kRecentFilesKey, m_recentFiles);
}

void MainWindow::closeEvent(QCloseEvent* event) {
    // A build on this PC dies with the engine.
    if (m_localBuild && m_localBuild->isRunning()) {
        const auto answer = QMessageBox::question(
            this, "Model Still Building",
            "A model is still being built on this PC. Quit anyway? The build is stopped and nothing is kept.",
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) {
            event->ignore();
            return;
        }
    }
    saveSettings();
    m_pendingImports.clear(); // don't start anything new while shutting down
    QMainWindow::closeEvent(event);
}

// ===========================================================================
// Drag and drop: .ply files dropped anywhere on the window are imported, and
// a dropped .gscene is opened.
// ===========================================================================

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (!event->mimeData()->hasUrls()) {
        return;
    }
    for (const QUrl& url : event->mimeData()->urls()) {
        if (url.isLocalFile() && (IsPlyFile(url.toLocalFile()) || IsSceneFile(url.toLocalFile()))) {
            event->acceptProposedAction();
            return;
        }
    }
}

void MainWindow::dropEvent(QDropEvent* event) {
    QStringList paths;
    for (const QUrl& url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            paths << url.toLocalFile();
        }
    }
    event->acceptProposedAction();
    // Deferred: openScenePath can show a dialog, which must not run inside the drop.
    QTimer::singleShot(0, this, [this, paths] {
        for (const QString& path : paths) {
            if (IsPlyFile(path)) importSplat(path);
            else if (IsSceneFile(path)) openScenePath(path);
        }
    });
}

// ===========================================================================
// Scene commands
// ===========================================================================

void MainWindow::openFiles(const QStringList& paths) {
    for (const QString& path : paths) {
        if (IsPlyFile(path)) {
            importSplat(path);
        } else if (IsSceneFile(path)) {
            // Before the first show the renderer doesn't exist yet; onInitialized opens it.
            if (m_viewport->renderer()) openScenePath(path);
            else m_pendingScenePath = path;
        } else {
            qWarning("Ignoring '%s': only .ply and .gscene files can be opened.", qPrintable(path));
        }
    }
}

void MainWindow::importSplat(const QString& path) {
    if (!QFileInfo(path).isFile()) {
        qWarning("Import failed: '%s' does not exist.", qPrintable(QDir::toNativeSeparators(path)));
        QMessageBox::warning(this, "Import Failed",
                             QString("The file could not be found:\n%1").arg(QDir::toNativeSeparators(path)));
        m_recentFiles.removeAll(path);
        rebuildRecentMenu();
        return;
    }
    m_pendingImports.append(path);
    startNextImport();
}

void MainWindow::startNextImport() {
    SplatRenderer* renderer = m_viewport->renderer();
    if (m_loadThread || m_sceneThread || m_pendingImports.isEmpty() || !renderer) {
        return; // busy (picked up when the current load or scene save/open finishes), idle, or GL not ready
    }

    // Count queued files against the shader's fixed-size transform array too.
    if (renderer->ModelCount() >= static_cast<size_t>(SplatRenderer::kMaxModels)) {
        const int skipped = m_pendingImports.size();
        m_pendingImports.clear();
        qWarning("Import skipped: the scene already holds the maximum of %d models.", SplatRenderer::kMaxModels);
        QMessageBox::warning(this, "Scene Full",
                             QString("The scene already holds the maximum of %1 models, so %2 file%3 "
                                     "could not be imported.\nDelete a model to make room.")
                                 .arg(SplatRenderer::kMaxModels).arg(skipped).arg(skipped == 1 ? "" : "s"));
        return;
    }

    const QString path = m_pendingImports.takeFirst();
    const QString fileName = QFileInfo(path).fileName();
    qInfo("Importing %s...", qPrintable(QDir::toNativeSeparators(path)));
    setImportBusy(fileName);

    // Parse on a worker thread: large scans take seconds and must not freeze
    // the editor. The renderer is only touched back on the GUI thread.
    auto splats = std::make_shared<std::vector<SplatVertex>>();
    auto sh = std::make_shared<std::shared_ptr<const SplatShTable>>(); // view-dependent colour, if the file has it
    // Wide path: folder names with any characters open (see LoadSplatPly).
    const std::filesystem::path nativePath = QDir::toNativeSeparators(path).toStdWString();
    auto original = std::make_shared<std::vector<SplatVertex>>(); // filled only when trimmed
    const bool trim = m_trimOnImportAction->isChecked();
    const TrimData trimSettings = m_trimSettings;
    m_loadThread = QThread::create([splats, sh, original, nativePath, trim, trimSettings] {
        *splats = LoadSplatPly(nativePath, sh.get()); // returns nothing (logged) if it runs out of memory
        if (trim && !splats->empty()) {
            try {
                std::vector<SplatVertex> trimmed = TrimSplats(*splats, trimSettings);
                if (!trimmed.empty() && trimmed.size() < splats->size()) { // never trim a scene down to nothing
                    *original = std::move(*splats);
                    *splats = std::move(trimmed);
                }
            } catch (const std::bad_alloc&) {
                // An exception leaving a QThread ends the program: import it untrimmed instead
                qWarning("Not enough memory to trim on import; the model is imported untrimmed.");
            }
        }
    });
    connect(m_loadThread, &QThread::finished, this, [this, splats, sh, original, path, trimSettings] {
        m_loadThread->deleteLater();
        m_loadThread = nullptr;
        try {
            finishImport(path, *splats, *original, trimSettings, *sh);
        } catch (const std::bad_alloc&) {
            // Caught here (not only in EditorApplication::notify) so the files still waiting get imported
            qWarning("Out of memory importing %s.", qPrintable(QDir::toNativeSeparators(path)));
            QMessageBox::warning(this, "Import Failed",
                                 QString("There isn't enough memory to add %1 to the scene.\n\n"
                                         "Remove some models or close other programs, then try again.")
                                     .arg(QFileInfo(path).fileName()));
        }
        startNextImport();
    });
    m_loadThread->start();
}

void MainWindow::finishImport(const QString& path, std::vector<SplatVertex>& splats,
                              std::vector<SplatVertex>& original, const TrimData& trimData,
                              std::shared_ptr<const SplatShTable> sh) {
    setImportBusy(m_pendingImports.isEmpty() ? QString() : QFileInfo(m_pendingImports.front()).fileName());

    const QString fileName = QFileInfo(path).fileName();
    SplatRenderer* renderer = m_viewport->renderer();
    if (splats.empty()) {
        // SplatLoader already printed the reason to std::cerr (shown in the Console).
        statusBar()->showMessage(QString("Failed to import %1 - see the Console for details.").arg(fileName),
                                 kStatusMessageMs);
        QMessageBox::warning(this, "Import Failed",
                             QString("No splats could be loaded from %1.\n\nThe file must be a 3D Gaussian "
                                     "Splatting .ply (x/y/z, scale_*, rot_*, opacity, f_dc_*). "
                                     "See the Console panel for details.").arg(fileName));
        return;
    }

    const size_t count = splats.size();
    const size_t originalCount = original.empty() ? count : original.size();
    renderer->SetSplats(splats, fileName.toStdString(), std::move(sh));
    // Downloaded models are deleted on sign-out, so they don't belong in Recent.
    if (!BackendClient::IsCachedModel(path)) {
        addRecentFile(path);
    }
    SplatModel* imported = renderer->GetModel(static_cast<int>(renderer->ModelCount()) - 1);
    const bool wasTrimmed = !original.empty();
    if (wasTrimmed) {
        imported->SetOriginal(std::move(original));
    }
    imported->SetTrimData(trimData, wasTrimmed);

    selectModel(static_cast<int>(renderer->ModelCount()) - 1);
    refreshScenePanels();

    const QString countText = QLocale().toString(static_cast<qulonglong>(count));
    QString summary = QString("%1 splats").arg(countText);
    if (originalCount > count) {
        summary += QString(", trimmed %1 of %2")
                       .arg(QLocale().toString(static_cast<qulonglong>(originalCount - count)),
                            QLocale().toString(static_cast<qulonglong>(originalCount)));
    }
    qInfo("Imported %s (%s).", qPrintable(fileName), qPrintable(summary));
    statusBar()->showMessage(QString("Imported %1 (%2)").arg(fileName, summary), kStatusMessageMs);
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (!m_stressTestRunning) {
        return QMainWindow::eventFilter(watched, event);
    }

    switch (event->type()) {
    case QEvent::Shortcut: //Keyboard shortcuts act on the scene
        return true;
    case QEvent::Close: //Closing mid-run would free what the test is using
        if (watched == this) {
            return true;
        }
        break;
    case QEvent::KeyPress:
    case QEvent::KeyRelease:
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::MouseButtonDblClick:
    case QEvent::Wheel:
    case QEvent::ContextMenu:
    case QEvent::DragEnter:
    case QEvent::DragMove:
    case QEvent::Drop:
    {
        //Only the stress test panel (the table, and the Stop button) may receive input
        auto* widget = qobject_cast<QWidget*>(watched);
        if (widget && widget != m_stressTestPanel && !m_stressTestPanel->isAncestorOf(widget)) {
            return true;
        }
        break;
    }
    default:
        break;
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::beginStressRun(bool stoppable) {
    m_stressTestRunning = true;
    m_stopStressTests = false;
    qApp->installEventFilter(this);
    m_stressTestPanel->SetRunning(true, stoppable);
}

void MainWindow::endStressRun() {
    //Deliver the queued input now, while the filter is still dropping it
    QCoreApplication::processEvents();
    m_stressTestRunning = false;
    qApp->removeEventFilter(this);
    m_stressTestPanel->SetRunning(false, false);
}

void MainWindow::runAllStressTests(bool onCurrent) {
    const QString runName = onCurrent ? "Test All (Current)" : "Test All";

    //Current mode tests the model that is selected now, so there has to be one
    QString targetName;
    if (onCurrent) {
        SplatRenderer* renderer = m_viewport->renderer();
        const int selected = renderer ? renderer->GetSelectedModel() : -1;
        if (selected < 0 || !renderer->GetModel(selected)) {
            statusBar()->showMessage("Test All (Current) needs a selected model. Select one in the Scene panel first.", kStatusMessageMs);
            return;
        }
        targetName = QString::fromStdString(renderer->GetModelName(selected));
    }

    struct Step {
        QString name;
        std::function<std::vector<StressResult>(StressTestRunner&)> run;
        bool isLoad = false; //Adds the test sphere the other tests then run on, so it is selected afterwards and a failure ends the run
    };
    //Load goes first, it adds the sphere the others work on. Delete goes last, it adds and removes a model
    const size_t count = m_stressTestPanel->SplatCount(); //From the spin box in the panel
    std::vector<Step> steps = {
        { "Load test", [count](StressTestRunner& runner) { return runner.TestLoad(count); }, true },
        { "Select test", [](StressTestRunner& runner) { return runner.TestSelect(); } },
        { "Move test", [](StressTestRunner& runner) { return runner.TestMove(); } },
        { "Trim test", [](StressTestRunner& runner) { return runner.TestTrim(); } },
        { "Undo/redo test", [](StressTestRunner& runner) { return runner.TestUndoRedo(); } },
        { "Export test", [](StressTestRunner& runner) { return runner.TestExport(); } },
        { "Delete test", [](StressTestRunner& runner) { return runner.TestDelete(); } },
    };
    if (onCurrent) {
        //Load still runs, on a saved copy of the selected model instead of a new sphere
        //The copy is removed again and the selected model stays selected, so a failed load does not stop the others
        steps.front().run = [](StressTestRunner& runner) { return runner.TestLoadCopy(); };
        steps.front().isLoad = false;
    }

    beginStressRun(true);
    //Which test the run is on, e.g. "Test All: running Move test (3 of 7)". The runner adds the exact step after it
    //progress is declared before the runner, the runner's callback uses it
    QString progress;
    StressTestRunner runner(m_viewport);
    runner.onStep = [this, &progress](const QString& step) {
        statusBar()->showMessage(QString("%1 - %2...").arg(progress, step));
        statusBar()->repaint(); //Draws it now, the test keeps the GUI thread busy until it ends
    };
    const int failedBefore = m_stressTestPanel->FailedCount(); //To tell this run's failures from earlier ones
    int ran = 0;
    double grandTotalMs = 0.0; //Every test's total added together
    bool stopped = false;
    bool failed = false;

    for (size_t i = 0; i < steps.size(); ++i) {
        progress = QString("%1: running %2 (%3 of %4)")
                       .arg(runName, steps[i].name).arg(i + 1).arg(steps.size());
        statusBar()->showMessage(progress + "...");
        //Repaint the status and let a click on Stop through, the tests themselves cannot be interrupted
        QCoreApplication::processEvents();
        if (m_stopStressTests) {
            stopped = true;
            break;
        }

        const std::vector<StressResult> results = steps[i].run(runner);
        if (results.empty()) {
            qWarning("%s: %s skipped.", qPrintable(runName), qPrintable(steps[i].name));
            if (steps[i].isLoad) {
                failed = true; //No sphere to run the others on, the renderer is not ready or the scene is full
                break;
            }
            continue;
        }
        grandTotalMs += m_stressTestPanel->AddResults(results, steps[i].name);
        ++ran;

        if (steps[i].isLoad) {
            //Same as an import, the new sphere becomes the selected model, which the other tests act on
            SplatRenderer* renderer = m_viewport->renderer();
            selectModel(static_cast<int>(renderer->ModelCount()) - 1);
            refreshScenePanels();
        }
    }

    const int failedSteps = m_stressTestPanel->FailedCount() - failedBefore; //Steps that failed during this run
    if (ran > 0) {
        QString label = stopped ? QString("%1: Total (stopped, %2 of %3 tests)").arg(runName).arg(ran).arg(steps.size())
                                : QString("%1: Total").arg(runName);
        QString tip = QString("The totals of every test that ran added together. Setup and clean-up are not timed, so this is less "
            "than how long %1 took to run.").arg(runName);
        if (onCurrent) {
            tip += QString(" Ran on the model '%1'.").arg(targetName);
        }
        if (failedSteps > 0) {
            label += QString(" (%1 failed)").arg(failedSteps);
            tip += " Failed steps are not included, so this total is incomplete.";
        }
        m_stressTestPanel->AddTotal(label, grandTotalMs, tip);
    }

    //The delete test briefly adds and removes a model, make sure the panels match the scene
    refreshScenePanels();
    endStressRun();

    QString message;
    if (failed) {
        message = QString("%1 cancelled: the sphere could not be loaded (the renderer is not ready or the scene is full).").arg(runName);
    }
    else if (stopped) {
        message = QString("%1 stopped: %2 of %3 tests ran.").arg(runName).arg(ran).arg(steps.size());
    }
    else {
        message = QString("%1 finished: %2 of %3 tests ran.").arg(runName).arg(ran).arg(steps.size());
    }
    if (failedSteps > 0) {
        //Failures are easy to miss in a long run, so say it in the status bar and the Console as well as the red rows
        message += QString(" WARNING: %1 step(s) failed, see the red rows in the Stress Test panel.").arg(failedSteps);
        qWarning("%s", qPrintable(message));
    }
    else {
        qInfo("%s", qPrintable(message));
    }
    statusBar()->showMessage(message, kStatusMessageMs);
}

void MainWindow::setMetricsRecording(bool on) {
    FrameMetrics& metrics = m_viewport->metrics();
    if (!on) {
        metrics.StopRecording(); // the results box opens once the last frames are processed
        statusBar()->showMessage("Recording stopped, saving...", kStatusMessageMs);
        return;
    }
    const FrameMetrics::StartResult result = metrics.StartRecording();
    if (result == FrameMetrics::StartResult::AlreadyRecording) return;
    if (result != FrameMetrics::StartResult::Started) {
        //Put the button back without re-entering this function
        const QSignalBlocker blocker(m_recordMetricsAction);
        m_recordMetricsAction->setChecked(false);
        if (result == FrameMetrics::StartResult::StillSaving) {
            //The last recording's final frames are still being processed (about half a second on heavy scenes)
            statusBar()->showMessage("Still saving the previous recording. Try again in a moment.", kStatusMessageMs);
        }
        else {
            QMessageBox::warning(this, "Record Metrics",
                                 "Could not start a recording. The metrics folder may not be writable "
                                 "(see the Console for details).");
        }
        return;
    }
    statusBar()->showMessage("Recording metrics. Press Ctrl+Shift+R (or the Record Metrics button) to stop.",
                             kStatusMessageMs);
}

void MainWindow::showRecordingSummary(const FrameMetrics::RecordingSummary& s) {
    if (m_recordMetricsAction && m_recordMetricsAction->isChecked()) {
        const QSignalBlocker blocker(m_recordMetricsAction);
        m_recordMetricsAction->setChecked(false);
    }

    const QLocale locale;
    const auto splats = [&](std::size_t n) { return locale.toString(static_cast<qulonglong>(n)); };
    const double dropPct = s.frames ? 100.0 * static_cast<double>(s.drops) / static_cast<double>(s.frames) : 0.0;
    QString text = QString(
        "<h3>Average frame rate: %1 FPS</h3>"
        "<table cellspacing='4'>"
        "<tr><td>Duration</td><td>%2 s (%3 frames)</td></tr>"
        "<tr><td>1% low / slowest second</td><td>%4 / %5 FPS</td></tr>"
        "<tr><td>Frame time avg / p95 / p99 / max</td><td>%6 / %7 / %8 / %9 ms</td></tr>"
        "<tr><td>Frame drops</td><td>%10 (%11% of frames, %12 missed refreshes)</td></tr>"
        "<tr><td>Splats</td><td>%13 - %14 (avg %15), up to %16 models</td></tr>"
        "<tr><td>Display refresh</td><td>%17 Hz</td></tr>")
        .arg(s.avgFps, 0, 'f', 1)
        .arg(s.durationSec, 0, 'f', 1).arg(s.frames)
        .arg(s.onePercentLowFps, 0, 'f', 1).arg(s.minSecondFps, 0, 'f', 1)
        .arg(s.avgFrameMs, 0, 'f', 2).arg(s.p95FrameMs, 0, 'f', 2).arg(s.p99FrameMs, 0, 'f', 2).arg(s.maxFrameMs, 0, 'f', 2)
        .arg(s.drops).arg(dropPct, 0, 'f', 1).arg(s.missedVsyncs)
        .arg(splats(s.minSplats), splats(s.maxSplats), splats(static_cast<std::size_t>(s.avgSplats + 0.5)))
        .arg(s.maxModels)
        .arg(s.refreshHz, 0, 'f', 0);
    if (s.pauses > 0) {
        text += QString("<tr><td>Pauses left out</td><td>%1 (idle frames over 1 s, e.g. window minimised)</td></tr>").arg(s.pauses);
    }
    text += "</table><p>Saved to the metrics <i>recordings</i> folder. To chart it, start the metrics dashboard "
            "(<code>packages/start-metrics.bat</code>) and open its <b>Engine</b> tab.</p>";

    qInfo("Recording saved: %s", qPrintable(QString::fromStdString(s.jsonPath)));
    statusBar()->showMessage(QString("Recording saved: average %1 FPS, %2 drops").arg(s.avgFps, 0, 'f', 1).arg(s.drops),
                             kStatusMessageMs);

    auto* box = new QMessageBox(this);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setWindowTitle("Metrics Recording");
    box->setTextFormat(Qt::RichText);
    box->setText(text);
    QPushButton* dashboardButton = box->addButton("Open Dashboard", QMessageBox::ActionRole);
    QPushButton* folderButton = box->addButton("Show Folder", QMessageBox::ActionRole);
    box->addButton(QMessageBox::Close);
    const QString folder = QString::fromStdString(m_viewport->metrics().RecordingDir());
    const QString id = QString::fromStdString(s.id);
    //Same port the dashboard server uses (packages/src/metrics-dashboard/server.js reads METRICS_PORT)
    bool portOk = false;
    int port = qEnvironmentVariableIntValue("METRICS_PORT", &portOk);
    if (!portOk || port <= 0 || port > 65535) port = 5010;
    const QString dashboardUrl = QString("http://localhost:%1/#/engine/%2").arg(port).arg(id);
    connect(box, &QMessageBox::buttonClicked, this, [dashboardButton, folderButton, folder, dashboardUrl](QAbstractButton* button) {
        if (button == dashboardButton) QDesktopServices::openUrl(QUrl(dashboardUrl));
        else if (button == folderButton) QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
    });
    box->open(); //Non-modal for the viewport: the editor keeps running behind it
}

void MainWindow::showTrimDialog() {
    auto* dialog = new TrimDialog(m_trimSettings, [this](const TrimData& d) { applyDefaultTrim(d); }, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
}

void MainWindow::applyDefaultTrim(const TrimData& trim) {
    m_trimSettings = trim;
    m_inspector->setDefaultTrim(trim);
    statusBar()->showMessage("Default trim settings saved. They apply to new imports.", kStatusMessageMs);
}

void MainWindow::applyModelTrim(const TrimData& settings) {
    SplatRenderer* renderer = m_viewport->renderer();
    SplatModel* model = renderer ? renderer->GetModel(renderer->GetSelectedModel()) : nullptr;
    if (!model) {
        return;
    }

    // Always trim from the untrimmed data so loosening the values brings detail back.
    model->KeepOriginal();
    const std::vector<SplatVertex>& source = model->SourceSplats();
    std::vector<SplatVertex> trimmed = TrimSplats(source, settings);
    if (trimmed.empty()) {
        QMessageBox::warning(this, "Trim Settings",
                             "These values would remove every splat, so the model was left unchanged.");
        return;
    }

    const size_t total = source.size();
    const size_t kept = trimmed.size();
    m_undo.clear(); //Splat removals on the stack refer to the old splat list
    renderer->ClearSelection();
    renderer->UpdateModel(model, trimmed);
    model->SetTrimData(settings, kept < total);
    refreshScenePanels();
    m_inspector->refreshTrim();

    const QString message = QString("Trimmed %1: kept %2 of %3 splats")
                                .arg(QString::fromStdString(model->GetName()),
                                     QLocale().toString(static_cast<qulonglong>(kept)),
                                     QLocale().toString(static_cast<qulonglong>(total)));
    qInfo("%s.", qPrintable(message));
    statusBar()->showMessage(message, kStatusMessageMs);
}

void MainWindow::untrimModel() {
    SplatRenderer* renderer = m_viewport->renderer();
    SplatModel* model = renderer ? renderer->GetModel(renderer->GetSelectedModel()) : nullptr;
    if (!model || !model->IsTrimmed()) {
        return;
    }

    // The untrimmed data is kept on the model, so Apply can trim it again later.
    const size_t total = model->SourceSplats().size();
    m_undo.clear(); //Splat removals on the stack refer to the old splat list
    renderer->ClearSelection();
    renderer->UpdateModel(model, model->SourceSplats());
    model->SetTrimData(model->GetTrimData(), false);
    refreshScenePanels();
    m_inspector->refreshTrim();

    const QString message = QString("Restored %1: %2 splats")
                                .arg(QString::fromStdString(model->GetName()),
                                     QLocale().toString(static_cast<qulonglong>(total)));
    qInfo("%s.", qPrintable(message));
    statusBar()->showMessage(message, kStatusMessageMs);
}

void MainWindow::selectModel(int index) {
    SplatRenderer* renderer = m_viewport->renderer();
    if (!renderer) {
        return;
    }
    //A confirmed splat selection belongs to one model. refreshScenePanels() re-selects the current model
    //after every edit, so only drop it when a different model is being selected.
    if (index != renderer->GetSelectedModel()) {
        renderer->ClearSelection();
    }
    renderer->SelectModel(index);
    m_inspector->setModel(renderer->GetModel(renderer->GetSelectedModel()));

    const bool hasSelection = renderer->GetSelectedModel() >= 0;
    m_renameAction->setEnabled(hasSelection);
    m_deleteAction->setEnabled(hasSelection);
    m_toggleVisibilityAction->setEnabled(hasSelection);
    m_resetPositionAction->setEnabled(hasSelection);
    m_deselectAction->setEnabled(hasSelection);
}

void MainWindow::renameModel(int index, const QString& name) {
    SplatRenderer* renderer = m_viewport->renderer();
    SplatModel* model = renderer ? renderer->GetModel(index) : nullptr;
    if (model && !name.isEmpty() && name.toStdString() != model->GetName()) {
        //push() runs redo(), which applies the new name
        m_undo.push(new RenameModelCommand(model, model->GetName(), name.toStdString()));
    }
    // Deferred: this can be reached from the outliner's own edit commit,
    // and rebuilding the tree in the middle of that is unsafe.
    QTimer::singleShot(0, this, [this] { refreshScenePanels(); });
}

void MainWindow::toggleModelHidden(int index) {
    SplatRenderer* renderer = m_viewport->renderer();
    SplatModel* model = renderer ? renderer->GetModel(index) : nullptr;
    if (!model) {
        return;
    }
    renderer->SetModelHidden(index, !model->GetIsHidden());
    setSceneModified(true); //Visibility is saved in the scene but isn't an undo step
    // Deferred: this can be reached from the outliner's context menu, and
    // rebuilding the tree in the middle of that is unsafe.
    QTimer::singleShot(0, this, [this] { refreshScenePanels(); });

    statusBar()->showMessage(QString("%1 %2").arg(QString::fromStdString(model->GetName()),
                                                  model->GetIsHidden() ? "hidden" : "shown"),
                             kStatusMessageMs);
}

void MainWindow::toggleCropBox() {

    CropBox& box = m_viewport->cropBox();
    if (box.active)
        cancelCropBox();
    else
    {
        SplatRenderer* renderer = m_viewport->renderer();
        SplatModel* model = renderer ? renderer->GetModel(renderer->GetSelectedModel()) : nullptr;
        if (!model) {
            statusBar()->showMessage("Select a model before adding a crop box.", kStatusMessageMs);
            return;
        }
        //Keep the box where and how big it was left. Only fit it the first time, or for a different model
    if (m_cropBoxModel != model) {
        box.transform = FitCropBoxToSplats(model->splats(), model->GetTransform());
        m_cropBoxModel = model;
    }
        box.removeInside = m_cropInsideAction->isChecked();
        box.active = true;
        statusBar()->showMessage("Crop box added. Press Delete or Enter to remove the splats, Esc to cancel.", kStatusMessageMs);
    }
}

void MainWindow::commitCropBoxEdit(const glm::mat4& before, const glm::mat4& after) {
    CropBox& box = m_viewport->cropBox();
    SplatRenderer* renderer = m_viewport->renderer();
    SplatModel* model = renderer ? renderer->GetModel(renderer->GetSelectedModel()) : nullptr;

    //Region mode, or no confirmed selection to carry: the drag only moved the box
    const bool carrying = box.moveContents && model && renderer->HasSelection()
                          && renderer->SelectionModel() == renderer->GetSelectedModel();
    if (!carrying) {
        m_undo.push(new MoveCropBoxCommand(&box, before, after));
        return;
    }

    //The splats confirmed with Enter go along with the box
    const std::vector<uint32_t> inside = renderer->Selection();
    const glm::mat4 deltaModel = WorldDeltaToModelSpace(after * glm::inverse(before), model->GetTransform());
    //Box and splats move together as a single undo step
    auto* step = new MoveCropBoxCommand(&box, before, after);
    step->setText(QString("Move %1 Splats").arg(inside.size()));
    new MoveSplatsCommand(renderer, model, inside, deltaModel, step); //Child of step, runs after it
    m_undo.push(step);
    refreshScenePanels();
}

void MainWindow::cancelCropBox() {
    m_viewport->cropBox().active = false;
    if (m_viewport->renderer()) m_viewport->renderer()->ClearSelection();
}

void MainWindow::confirmCropRegion() {
    SplatRenderer* renderer = m_viewport->renderer();
    SplatModel* model = renderer ? renderer->GetModel(renderer->GetSelectedModel()) : nullptr;
    const CropBox& box = m_viewport->cropBox();
    if (!box.active || !model) {
        return;
    }

    //Releasing mid-move would drop the preview and the move would never be baked into the splats
    if (m_viewport->isBoxEditInProgress()) {
        return;
    }

    //Already confirmed: release the splats so the box can be repositioned over a new region
    if (renderer->HasSelection()) {
        renderer->ClearSelection();
        statusBar()->showMessage("Selection released. Position the box and press Enter to confirm a new region.", kStatusMessageMs);
        return;
    }

    std::vector<uint32_t> inside = CollectSplatsInBox(model->splats(), model->GetTransform(), box.transform);
    if (inside.empty()) {
        statusBar()->showMessage("The crop box doesn't select any splats.", kStatusMessageMs);
        return;
    }
    const size_t count = inside.size();
    renderer->SetSelection(renderer->GetSelectedModel(), std::move(inside));
    statusBar()->showMessage(QString("%1 splats confirmed. Drag the gizmo to move them, Enter to release.")
                                 .arg(QLocale().toString(static_cast<qulonglong>(count))), kStatusMessageMs);
}

void MainWindow::applyCropBox() {
    SplatRenderer* renderer = m_viewport->renderer();
    SplatModel* model = renderer ? renderer->GetModel(renderer->GetSelectedModel()) : nullptr;
    const CropBox& box = m_viewport->cropBox();
    if (!box.active || !model) {
        return;
    }

    std::vector<uint8_t> keep;
    if (renderer->HasSelection() && renderer->SelectionModel() == renderer->GetSelectedModel()) {
        //A confirmed selection is what gets removed, even if the box has since been moved off it
        keep.assign(model->splats().size(), 1);
        for (uint32_t index : renderer->Selection()) {
            if (index < keep.size()) keep[index] = 0;
        }
    }
    else {
        keep = ComputeCropKeepMask(model->splats(), model->GetTransform(), box);
    }
    removeSplats(model, keep, "The crop box doesn't select any splats.");
}

void MainWindow::deleteColorSelection() {
    SplatRenderer* renderer = m_viewport->renderer();
    SplatModel* model = renderer ? renderer->GetModel(renderer->GetSelectedModel()) : nullptr;
    if (!model || !m_viewport->hasColorSelection()) return;

    std::vector<uint8_t> keep(model->splats().size(), 1);
    for (uint32_t index : renderer->Selection()) {
        if (index < keep.size()) keep[index] = 0;
    }
    removeSplats(model, keep, "No splats are selected.");
}

void MainWindow::commitColorSelectionMove(const glm::mat4& deltaWorld) {
    SplatRenderer* renderer = m_viewport->renderer();
    SplatModel* model = renderer ? renderer->GetModel(renderer->GetSelectedModel()) : nullptr;
    if (!model || !m_viewport->hasColorSelection()) return;

    const std::vector<uint32_t> indices = renderer->Selection();
    if (indices.back() >= model->splats().size()) return;
    m_undo.push(new MoveSplatsCommand(renderer, model, indices, WorldDeltaToModelSpace(deltaWorld, model->GetTransform())));
    refreshScenePanels();
}

void MainWindow::removeSplats(SplatModel* model, const std::vector<uint8_t>& keep, const QString& noneMessage) {
    SplatRenderer* renderer = m_viewport->renderer();
    //Removing every splat will leave an empty model, remove the model instead
    //Counted from the mask first so no need to copy it
    const size_t removeCount = static_cast<size_t>(std::count(keep.begin(), keep.end(), uint8_t(0)));
    if (removeCount > 0 && removeCount == keep.size()) {
        const QString name = QString::fromStdString(model->GetName());
        cancelCropBox(); //The box belongs to the model that is about to go
        //Undoable, unlike deleteSelectedModel. The restored model is a new object, so older
        //commands that point at this one have to go first
        m_undo.clear();
        m_undo.push(new DeleteModelCommand(renderer, model, [this] {
            m_inspector->setModel(nullptr); //Drop the pointer before the model is freed
            m_cropBoxModel = nullptr;       //The address may be reused by the next model
        }));
        const QString message = QString("Removed every splat of %1, so the model was deleted (Ctrl+Z to undo)").arg(name);
        qInfo("%s.", qPrintable(message));
        statusBar()->showMessage(message, kStatusMessageMs);
        return;
    }

    auto* command = new RemoveSplatsCommand(renderer, model, keep);
    if (command->RemovedCount() == 0) {
        delete command;
        statusBar()->showMessage(noneMessage, kStatusMessageMs);
        return;
    }

    const size_t removed = command->RemovedCount();
    m_undo.push(command); //Runs redo(), which removes the splats
    refreshScenePanels();

    const QString message = QString("Removed %1 splats from %2")
                                .arg(QLocale().toString(static_cast<qulonglong>(removed)),
                                     QString::fromStdString(model->GetName()));
    qInfo("%s.", qPrintable(message));
    statusBar()->showMessage(message, kStatusMessageMs);
}

void MainWindow::deleteSelectedModel() {
    SplatRenderer* renderer = m_viewport->renderer();
    if (!renderer || renderer->GetSelectedModel() < 0) {
        return;
    }
    const int index = renderer->GetSelectedModel();
    const QString name = QString::fromStdString(renderer->GetModelName(index));

    m_inspector->setModel(nullptr); // drop the pointer before the model is freed
    m_cropBoxModel = nullptr; //The address may be reused by the next model
    renderer->ClearSelection(); //Model indices shift when one is removed
    m_undo.clear(); //For now clear stack if delete
    renderer->RemoveModel(index);
    refreshScenePanels();

    qInfo("Removed %s from the scene.", qPrintable(name));
    statusBar()->showMessage(QString("Removed %1 from the scene").arg(name), kStatusMessageMs);
}

void MainWindow::setRenderMode(int mode) {
    const auto renderMode = static_cast<SplatRenderer::RenderMode>(mode);
    (renderMode == SplatRenderer::RenderMode::GaussianSplat ? m_gaussianAction : m_pointCloudAction)
        ->setChecked(true);
    m_modeLabel->setText(RenderModeName(renderMode));
    if (SplatRenderer* renderer = m_viewport->renderer()) {
        renderer->SetRenderMode(renderMode);
    }
}

void MainWindow::exportModels() {
    SplatRenderer* renderer = m_viewport->renderer();
    if (!renderer || renderer->ModelCount() == 0 || m_exportThread) {
        return;
    }

    const int selected = renderer->GetSelectedModel();
    const QString selectedName = selected >= 0 ? QString::fromStdString(renderer->GetModelName(selected)) : QString();
    ExportDialog dialog(selectedName, selected >= 0 ? renderer->GetSplatCount(selected) : 0,
                        renderer->TotalSplatCount(), this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const ExportOptions options = dialog.options();
    const bool wholeScene = dialog.wholeScene();

    // Suggest "<model name>.<ext>" (or "scene.<ext>") in the last export folder.
    const QString extension = ExportFormatExtension(options.format);
    QString baseName = wholeScene ? QStringLiteral("scene") : QFileInfo(selectedName).completeBaseName();
    if (baseName.isEmpty()) baseName = QStringLiteral("model");
    QSettings settings;
    const QString folder = settings.value(kExportFolderKey, m_assets->folder()).toString();
    QString path = QFileDialog::getSaveFileName(
        this, "Export", QDir(folder).filePath(baseName + extension),
        QString("%1 (*%2)").arg(ExportFormatName(options.format), extension));
    if (path.isEmpty()) {
        return;
    }
    if (!path.endsWith(extension, Qt::CaseInsensitive)) {
        path += extension;
    }
    settings.setValue(kExportFolderKey, QFileInfo(path).absolutePath());

    // Snapshot the splats: the user can delete or move models while the export runs.
    auto splatData = std::make_shared<std::vector<std::vector<SplatVertex>>>();
    auto transforms = std::make_shared<std::vector<glm::mat4>>();
    try {
        for (int i = 0; i < static_cast<int>(renderer->ModelCount()); ++i) {
            if (!wholeScene && i != selected) continue;
            const SplatModel* model = renderer->GetModel(i);
            splatData->push_back(model->splats());
            transforms->push_back(model->GetTransform());
        }
    } catch (const std::bad_alloc&) {
        // The snapshot is a full copy of the splats; a big scene can need more memory than is free
        qWarning("Not enough memory to copy the scene for export.");
        QMessageBox::warning(this, "Export Failed",
                             "There isn't enough memory to export this.\n\n"
                             "Export one model at a time, or close other programs and try again.");
        return;
    }

    const QString fileName = QFileInfo(path).fileName();
    qInfo("Exporting %s...", qPrintable(QDir::toNativeSeparators(path)));
    m_exportAction->setEnabled(false);
    statusBar()->showMessage(QString("Exporting %1...").arg(fileName));

    auto result = std::make_shared<ExportResult>();
    const std::filesystem::path nativePath = path.toStdWString();
    m_exportThread = QThread::create([splatData, transforms, result, nativePath, options] {
        std::vector<ExportSource> sources;
        for (size_t i = 0; i < splatData->size(); ++i) {
            sources.push_back({ &(*splatData)[i], (*transforms)[i] });
        }
        *result = ExportSplats(sources, nativePath, options);
    });
    connect(m_exportThread, &QThread::finished, this, [this, result, path, fileName] {
        m_exportThread->deleteLater();
        m_exportThread = nullptr;
        refreshScenePanels(); // re-enables the export action

        if (!result->ok) {
            qWarning("Export of %s failed: %s", qPrintable(fileName), result->error.c_str());
            statusBar()->showMessage(QString("Export of %1 failed").arg(fileName), kStatusMessageMs);
            QMessageBox::warning(this, "Export Failed",
                                 QString("%1 could not be exported.\n\n%2")
                                     .arg(fileName, QString::fromStdString(result->error)));
            return;
        }

        const QLocale locale;
        QString summary = QString("%1 splats").arg(locale.toString(static_cast<qulonglong>(result->splatCount)));
        if (result->triangleCount > 0) {
            summary += QString(", %1 triangles").arg(locale.toString(static_cast<qulonglong>(result->triangleCount)));
        }
        summary += QString(", %1").arg(locale.formattedDataSize(QFileInfo(path).size()));
        // An .obj mesh also writes its material and colour texture, which must stay beside it.
        QStringList extras;
        for (const std::filesystem::path& extra : result->extraFiles) {
            extras << QString::fromStdWString(extra.filename().wstring());
        }
        if (!extras.isEmpty()) {
            summary += QString(", plus %1").arg(extras.join(" and "));
        }
        qInfo("Exported %s (%s).", qPrintable(QDir::toNativeSeparators(path)), qPrintable(summary));
        statusBar()->showMessage(QString("Exported %1 (%2)").arg(fileName, summary), kStatusMessageMs);
    });
    m_exportThread->start();
}

// ===========================================================================
// Scene files (.gscene, see scene/SceneFile.h)
// ===========================================================================

void MainWindow::setSceneModified(bool dirty) {
    m_sceneModified = dirty;
    if (dirty) ++m_modifyCount;
    if (m_saveSceneAction)
        m_saveSceneAction->setText(dirty ? "&Save Scene*" : "&Save Scene");
}

void MainWindow::updateWindowTitle() {
    setWindowTitle(m_scenePath.isEmpty()
                       ? kAppTitle
                       : QString("%1 - %2").arg(QFileInfo(m_scenePath).completeBaseName(), kAppTitle));
}

bool MainWindow::confirmReplaceScene(const QString& action) {
    const SplatRenderer* renderer = m_viewport->renderer();
    if (!renderer || renderer->ModelCount() == 0) {
        return true;
    }
    const size_t count = renderer->ModelCount();
    const auto answer = QMessageBox::question(
        this, action,
        QString("This removes the %1 model%2 in the current scene. Changes since the scene was last saved "
                "are lost.\n\nContinue?")
            .arg(count)
            .arg(count == 1 ? "" : "s"),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    return answer == QMessageBox::Yes;
}

void MainWindow::clearScene() {
    SplatRenderer* renderer = m_viewport->renderer();
    if (!renderer) {
        return;
    }
    cancelCropBox();
    m_inspector->setModel(nullptr); // drop the pointer before the models are freed
    m_cropBoxModel = nullptr;
    m_undo.clear(); // commands point at the models about to go
    while (renderer->ModelCount() > 0) {
        renderer->RemoveModel(static_cast<int>(renderer->ModelCount()) - 1);
    }
    refreshScenePanels();
}

void MainWindow::newScene() {
    if (m_sceneThread) {
        return;
    }
    if (m_loadThread || !m_pendingImports.isEmpty()) {
        statusBar()->showMessage("Wait for the imports to finish first.", kStatusMessageMs);
        return;
    }
    if (!confirmReplaceScene("New Scene")) {
        return;
    }
    clearScene();
    m_scenePath.clear();
    setSceneModified(false);
    updateWindowTitle();
    qInfo("Started a new scene.");
    statusBar()->showMessage("New scene", kStatusMessageMs);
}

void MainWindow::saveScene(bool saveAs) {
    SplatRenderer* renderer = m_viewport->renderer();
    if (!renderer || renderer->ModelCount() == 0 || m_sceneThread) {
        return;
    }

    QString path = m_scenePath;
    if (saveAs || path.isEmpty()) {
        QSettings settings;
        QString folder = settings.value(kSceneFolderKey).toString();
        if (folder.isEmpty()) {
            folder = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        }
        const QString name = m_scenePath.isEmpty() ? QStringLiteral("Untitled")
                                                   : QFileInfo(m_scenePath).completeBaseName();
        path = QFileDialog::getSaveFileName(this, "Save Scene",
                                            QDir(folder).filePath(name + kSceneExtension), kSceneFilter);
        if (path.isEmpty()) {
            return;
        }
        if (!IsSceneFile(path)) {
            path += kSceneExtension;
        }
        settings.setValue(kSceneFolderKey, QFileInfo(path).absolutePath());
    }

    // Snapshot the scene: the user can keep editing while it is written.
    auto scene = std::make_shared<Scene>();
    scene->gaussianMode = m_gaussianAction->isChecked();
    try {
        for (int i = 0; i < static_cast<int>(renderer->ModelCount()); ++i) {
            const SplatModel* model = renderer->GetModel(i);
            SceneModel entry;
            entry.name = model->GetName();
            entry.splats = model->splats();
            entry.transform = model->GetTransform();
            entry.hidden = model->GetIsHidden();
            entry.trim = model->GetTrimData();
            entry.trimmed = model->IsTrimmed();
            if (entry.trimmed) {
                entry.original = model->SourceSplats(); // the untrimmed splats, so the trim can still be undone
            }
            scene->models.push_back(std::move(entry));
        }
    } catch (const std::bad_alloc&) {
        // The snapshot is a full copy of every model; the scene itself is untouched
        qWarning("Not enough memory to copy the scene for saving.");
        QMessageBox::warning(this, "Save Failed",
                             "There isn't enough memory to save the scene right now. Nothing was changed.\n\n"
                             "Close other programs and try again, or export the models one at a time.");
        return;
    }

    const QString fileName = QFileInfo(path).fileName();
    const size_t modelCount = scene->models.size();
    const quint64 savedAtModifyCount = m_modifyCount; //Edits made while the file is written are not in it
    qInfo("Saving scene %s...", qPrintable(QDir::toNativeSeparators(path)));
    statusBar()->showMessage(QString("Saving %1...").arg(fileName));

    auto result = std::make_shared<SceneResult>();
    m_sceneThread = QThread::create([scene, result, path] {
        // An exception leaving a QThread ends the program
        try {
            *result = SaveScene(*scene, path);
        } catch (const std::bad_alloc&) {
            *result = SceneResult();
            result->error = "There isn't enough memory to save the scene. The previous save, if any, is unchanged.";
        }
    });
    connect(m_sceneThread, &QThread::finished, this, [this, result, path, fileName, modelCount, savedAtModifyCount] {
        m_sceneThread->deleteLater();
        m_sceneThread = nullptr;
        refreshScenePanels(); // re-enables the scene actions
        startNextImport();    // imports asked for during the save were held back

        if (!result->ok) {
            qWarning("Saving %s failed: %s", qPrintable(fileName), qPrintable(result->error));
            statusBar()->showMessage(QString("Saving %1 failed").arg(fileName), kStatusMessageMs);
            QMessageBox::warning(this, "Save Failed",
                                 QString("The scene could not be saved.\n\n%1").arg(result->error));
            return;
        }
        m_scenePath = path;
        if (m_modifyCount == savedAtModifyCount) setSceneModified(false); //Otherwise the * stays: newer edits are unsaved
        updateWindowTitle();
        const QString summary = QString("%1 model%2").arg(modelCount).arg(modelCount == 1 ? "" : "s");
        qInfo("Saved scene %s (%s).", qPrintable(QDir::toNativeSeparators(path)), qPrintable(summary));
        statusBar()->showMessage(QString("Saved %1 (%2)").arg(fileName, summary), kStatusMessageMs);
    });
    m_sceneThread->start();
    refreshScenePanels(); // disables the scene actions until the save is done
}

void MainWindow::openScene() {
    QSettings settings;
    QString folder = settings.value(kSceneFolderKey).toString();
    if (folder.isEmpty()) {
        folder = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    }
    const QString path = QFileDialog::getOpenFileName(this, "Open Scene", folder,
                                                      kSceneFilter + ";;All files (*.*)");
    if (path.isEmpty()) {
        return;
    }
    settings.setValue(kSceneFolderKey, QFileInfo(path).absolutePath());
    openScenePath(path);
}

void MainWindow::openScenePath(const QString& path) {
    SplatRenderer* renderer = m_viewport->renderer();
    if (!renderer) {
        m_pendingScenePath = path; // opened by onInitialized
        return;
    }
    if (m_sceneThread) {
        statusBar()->showMessage("A scene is already being saved or opened.", kStatusMessageMs);
        return;
    }
    if (m_loadThread || !m_pendingImports.isEmpty()) {
        QMessageBox::information(this, "Open Scene", "Wait for the current imports to finish, then open the scene.");
        return;
    }
    if (!QFileInfo(path).isFile()) {
        QMessageBox::warning(this, "Open Scene",
                             QString("The file could not be found:\n%1").arg(QDir::toNativeSeparators(path)));
        return;
    }
    if (!confirmReplaceScene("Open Scene")) {
        return;
    }

    const QString fileName = QFileInfo(path).fileName();
    qInfo("Opening scene %s...", qPrintable(QDir::toNativeSeparators(path)));
    m_loadingLabel->setText(QString("Opening %1...").arg(fileName));
    m_loadingLabel->setVisible(true);
    m_loadingBar->setVisible(true);
    setCursor(Qt::BusyCursor);

    // Read every .ply on a worker thread; the current scene stays untouched until it has loaded.
    auto scene = std::make_shared<Scene>();
    auto result = std::make_shared<SceneResult>();
    m_sceneThread = QThread::create([scene, result, path] {
        // An exception leaving a QThread ends the program
        try {
            *result = LoadScene(path, *scene);
        } catch (const std::bad_alloc&) {
            *scene = Scene(); // free what was read so far
            *result = SceneResult();
            result->error = "There isn't enough memory to open this scene. Close other programs and try again.";
        }
    });
    connect(m_sceneThread, &QThread::finished, this, [this, scene, result, path, fileName] {
        m_sceneThread->deleteLater();
        m_sceneThread = nullptr;
        setImportBusy(QString()); // hides the progress bar
        // Imports asked for while the scene loaded were held back; they join the opened scene.
        startNextImport();

        if (!result->ok) {
            refreshScenePanels();
            qWarning("Opening %s failed: %s", qPrintable(fileName), qPrintable(result->error));
            statusBar()->showMessage(QString("Opening %1 failed").arg(fileName), kStatusMessageMs);
            QMessageBox::warning(this, "Open Scene Failed",
                                 QString("The scene could not be opened.\n\n%1").arg(result->error));
            return;
        }

        clearScene();
        SplatRenderer* renderer = m_viewport->renderer();
        QStringList warnings = result->warnings;
        int skipped = 0;
        for (SceneModel& entry : scene->models) {
            if (renderer->ModelCount() >= static_cast<size_t>(SplatRenderer::kMaxModels)) {
                ++skipped;
                continue;
            }
            renderer->SetSplats(entry.splats, entry.name);
            const int index = static_cast<int>(renderer->ModelCount()) - 1;
            SplatModel* model = renderer->GetModel(index);
            model->SetTransform(entry.transform);
            const bool trimmed = entry.trimmed && !entry.original.empty();
            if (trimmed) {
                model->SetOriginal(std::move(entry.original));
            }
            model->SetTrimData(entry.trim, trimmed);
            renderer->SetModelHidden(index, entry.hidden);
        }
        if (skipped > 0) {
            warnings << QString("The scene holds more than the maximum of %1 models, so the last %2 were left out.")
                            .arg(SplatRenderer::kMaxModels)
                            .arg(skipped);
        }

        setRenderMode(static_cast<int>(scene->gaussianMode ? SplatRenderer::RenderMode::GaussianSplat
                                                           : SplatRenderer::RenderMode::PointCloud));
        selectModel(-1);
        refreshScenePanels();
        m_scenePath = path;
        setSceneModified(false);
        updateWindowTitle();

        const size_t count = renderer->ModelCount();
        const QString summary = QString("%1 model%2").arg(count).arg(count == 1 ? "" : "s");
        qInfo("Opened scene %s (%s).", qPrintable(QDir::toNativeSeparators(path)), qPrintable(summary));
        statusBar()->showMessage(QString("Opened %1 (%2)").arg(fileName, summary), kStatusMessageMs);
        for (const QString& warning : warnings) {
            qWarning("%s", qPrintable(warning));
        }
        if (!warnings.isEmpty()) {
            QMessageBox::warning(this, "Scene Opened With Problems",
                                 QString("%1 was opened, but:\n\n- %2").arg(fileName, warnings.join("\n- ")));
        }
    });
    m_sceneThread->start();
    refreshScenePanels(); // disables the scene actions until the scene has loaded
}

// ===========================================================================
// Generating a model (on this PC, no server)
// ===========================================================================

void MainWindow::showGenerateDialog() {
    if (m_localBuild->isRunning()) {
        QMessageBox::information(this, "Generate Model",
                                 "A model is already being built. Wait for it to finish or cancel it first.");
        return;
    }
    GenerateModelDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    const GenerationRequest request = dialog.request();
    m_buildFollowUp = dialog.followUp();
    m_buildName = request.name.isEmpty() ? QStringLiteral("New model") : request.name;
    m_buildClock.start();
    setBuildBusy(true);
    m_buildText = QString("%1: preparing...").arg(m_buildName);
    refreshBuildLabel();
    m_buildBar->setRange(0, 0);
    qInfo("Building %s on this PC from %lld file(s)...", qPrintable(m_buildName),
          static_cast<long long>(request.files.size()));
    // May answer with finished() straight away (e.g. a tool went missing since the dialog checked).
    m_localBuild->start(request, m_buildFollowUp.copyFolder);
}

void MainWindow::onBuildStatus(const JobStatus& status) {
    if (status.isFinished()) {
        return; // onBuildFinished reports the outcome
    }
    QString text = QString("%1: %2").arg(m_buildName, BuildPhaseLabel(status.phase));
    if (!status.detail.isEmpty()) {
        text += QString(" (%1)").arg(status.detail);
    }
    m_buildText = text;
    refreshBuildLabel();
    m_buildBar->setRange(0, 1000);
    m_buildBar->setValue(qBound(0, qRound(status.progress * 1000.0), 1000));
}

void MainWindow::onBuildFinished(const QString& plyPath, const QString& error) {
    const QString name = m_buildName;
    const QString elapsed = ElapsedText(m_buildClock.elapsed());
    setBuildBusy(false);

    if (error == QLatin1String("Cancelled.")) {
        qInfo("Building %s on this PC was cancelled.", qPrintable(name));
        statusBar()->showMessage(QString("Building %1 was cancelled").arg(name), kStatusMessageMs);
        return;
    }
    if (!error.isEmpty()) {
        const QString log = QDir::toNativeSeparators(m_localBuild->logPath());
        qWarning("Building %s on this PC failed: %s (log: %s)", qPrintable(name), qPrintable(error), qPrintable(log));
        statusBar()->showMessage(QString("Building %1 failed - see the Console for details.").arg(name),
                                 kStatusMessageMs);
        QMessageBox::warning(this, "Generate Model Failed",
                             QString("%1 couldn't be built.\n\n%2\n\nFull tool output:\n%3").arg(name, error, log));
        return;
    }

    qInfo("%s was built on this PC in %s: %s", qPrintable(name), qPrintable(elapsed),
          qPrintable(QDir::toNativeSeparators(plyPath)));
    statusBar()->showMessage(QString("Built %1 in %2").arg(QFileInfo(plyPath).fileName(), elapsed), kStatusMessageMs);
    // The .ply is already saved in the chosen folder; only an .obj copy is left to make. That reads
    // the .ply anyway, so it also does the import from the same read.
    if (m_buildFollowUp.copy != GenerationFollowUp::Copy::None) {
        saveGeneratedObj(plyPath, m_buildFollowUp);
    } else if (m_buildFollowUp.importIntoScene) {
        importSplat(plyPath);
    }
}

void MainWindow::cancelBuild() {
    if (!m_localBuild->isRunning()) {
        return;
    }
    const auto answer = QMessageBox::question(this, "Cancel Build",
                                              "Stop building this model on this PC? Nothing is kept.",
                                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer == QMessageBox::Yes) {
        m_localBuild->cancel(); // finished("Cancelled.") resets the status bar
    }
}

void MainWindow::setBuildBusy(bool busy) {
    m_buildLabel->setVisible(busy);
    m_buildBar->setVisible(busy);
    m_buildCancel->setVisible(busy);
    if (busy) {
        m_buildTick->start();
    } else {
        m_buildTick->stop();
        m_buildText.clear();
        m_buildLabel->clear();
    }
}

void MainWindow::refreshBuildLabel() {
    if (m_buildText.isEmpty()) return;
    m_buildLabel->setText(m_buildText + QString("  |  %1").arg(ElapsedText(m_buildClock.elapsed())));
}

void MainWindow::saveGeneratedObj(const QString& plyPath, const GenerationFollowUp& followUp) {
    if (m_copyThread) {
        qWarning("A model copy is already being saved; the .obj of %s was skipped. Use File > Export instead.",
                 qPrintable(QFileInfo(plyPath).fileName()));
        if (followUp.importIntoScene) {
            importSplat(plyPath);
        }
        return;
    }

    // "<model>.obj" next to the .ply, or "<model> (2).obj" etc. so an earlier copy is never overwritten.
    const QFileInfo ply(plyPath);
    const QDir folder = ply.absoluteDir();
    const QString baseName = ply.completeBaseName();
    QString dest = folder.filePath(baseName + ".obj");
    for (int n = 2; QFileInfo::exists(dest); ++n) {
        dest = folder.filePath(QString("%1 (%2).obj").arg(baseName).arg(n));
    }
    const QString fileName = QFileInfo(dest).fileName();

    ExportOptions options;
    options.format = ExportFormat::Obj;
    options.geometry = followUp.copy == GenerationFollowUp::Copy::ObjMesh ? ExportGeometry::Mesh : ExportGeometry::Points;

    qInfo("Converting the new model to %s...", qPrintable(QDir::toNativeSeparators(dest)));
    auto result = std::make_shared<ExportResult>();
    const std::filesystem::path source = QDir::toNativeSeparators(plyPath).toStdWString();
    const std::filesystem::path nativeDest = dest.toStdWString();
    // Import the splats read for the copy rather than reading the .ply a second time.
    const bool importAfter = followUp.importIntoScene;
    auto splats = std::make_shared<std::vector<SplatVertex>>();
    auto sh = std::make_shared<std::shared_ptr<const SplatShTable>>(); // view-dependent colour, read only when imported
    auto original = std::make_shared<std::vector<SplatVertex>>(); // filled only when trimmed
    const bool trim = m_trimOnImportAction->isChecked();
    const TrimData trimSettings = m_trimSettings;
    // Load and convert on a worker thread: big scans take seconds and the .obj can be hundreds of MB.
    m_copyThread = QThread::create([result, splats, sh, original, source, nativeDest, options, importAfter, trim,
                                    trimSettings] {
        *splats = LoadSplatPly(source, importAfter ? sh.get() : nullptr);
        if (splats->empty()) {
            result->error = "The new model could not be read.";
            return;
        }
        *result = ExportSplats({ ExportSource{ splats.get(), glm::mat4(1.0f) } }, nativeDest, options);
        // Trimmed after the export, so the .obj holds every splat, as File > Export of the .ply would.
        if (importAfter && trim) {
            try {
                std::vector<SplatVertex> trimmed = TrimSplats(*splats, trimSettings);
                if (!trimmed.empty() && trimmed.size() < splats->size()) { // never trim a scene down to nothing
                    *original = std::move(*splats);
                    *splats = std::move(trimmed);
                }
            } catch (const std::bad_alloc&) {
                // An exception leaving a QThread ends the program: import it untrimmed instead
                qWarning("Not enough memory to trim the new model; it is imported untrimmed.");
            }
        }
    });
    connect(m_copyThread, &QThread::finished, this,
            [this, result, splats, sh, original, plyPath, dest, fileName, importAfter, trimSettings] {
        m_copyThread->deleteLater();
        m_copyThread = nullptr;
        if (importAfter && !splats->empty()) {
            SplatRenderer* renderer = m_viewport->renderer();
            if (renderer && renderer->ModelCount() < static_cast<size_t>(SplatRenderer::kMaxModels)) {
                finishImport(plyPath, *splats, *original, trimSettings, *sh);
            } else {
                importSplat(plyPath); // GL not ready or scene full: the import queue handles (and reports) both
            }
        }
        if (!result->ok) {
            qWarning("Saving %s failed: %s", qPrintable(fileName), result->error.c_str());
            statusBar()->showMessage(QString("Saving %1 failed").arg(fileName), kStatusMessageMs);
            QMessageBox::warning(this, "Save Copy Failed",
                                 QString("%1 could not be saved.\n\n%2").arg(fileName, QString::fromStdString(result->error)));
            return;
        }
        const QLocale locale;
        QStringList extras; // a mesh .obj's material and colour texture
        for (const std::filesystem::path& extra : result->extraFiles) {
            extras << QString::fromStdWString(extra.filename().wstring());
        }
        qInfo("Saved %s (%s splats, %s)%s", qPrintable(QDir::toNativeSeparators(dest)),
              qPrintable(locale.toString(static_cast<qulonglong>(result->splatCount))),
              qPrintable(locale.formattedDataSize(QFileInfo(dest).size())),
              qPrintable(extras.isEmpty() ? QString() : QString(" with %1 beside it").arg(extras.join(" and "))));
        statusBar()->showMessage(QString("Saved %1").arg(fileName), kStatusMessageMs);
    });
    m_copyThread->start();
}

void MainWindow::toggleDevMode()
{
    m_devMode = !m_devMode;
    updateDevModeAction();
}

void MainWindow::updateDevModeAction()
{
    if (m_devModeAction)
        m_devModeAction->setText(m_devMode ? "Developer Mode: &On" : "Developer Mode: &Off");

    //The inspector's selected splat count is developer-only too. The inspector exists after the first call
    if (m_inspector)
        m_inspector->setDevMode(m_devMode);

    //Stats overlay and metrics recording are developer-only. A hidden action also stops its shortcut from firing.
    //These can run before the actions or the viewport exist, so check them first
    if (m_statsOverlayAction) {
        m_statsOverlayAction->setVisible(m_devMode);
        if (m_viewport)
            m_viewport->setShowImGuiStats(m_devMode && m_statsOverlayAction->isChecked());
    }
    if (m_recordMetricsAction) {
        //Stop an active recording so it isn't left running with no way to end it
        if (!m_devMode && m_recordMetricsAction->isChecked())
            m_recordMetricsAction->setChecked(false);
        m_recordMetricsAction->setVisible(m_devMode);
    }

    //This can run before the dock is created, so check it exists first
    if (m_stressTestPanel) {
        //The panel's parent is the QDockWidget that addPanelDock wrapped it in
        if (auto* dock = qobject_cast<QDockWidget*>(m_stressTestPanel->parentWidget())) {
            dock->setVisible(m_devMode);
            //Also hide its entry in the Window menu so it can't be reopened outside dev mode
            dock->toggleViewAction()->setVisible(m_devMode);
        }
    }
}

void MainWindow::refreshScenePanels() {
    SplatRenderer* renderer = m_viewport->renderer();
    if (!renderer) {
        return;
    }
    m_outliner->rebuild(*renderer);
    selectModel(renderer->GetSelectedModel());
    m_exportAction->setEnabled(renderer->ModelCount() > 0 && !m_exportThread);

    //Imports, generated models and deletes change the count without going through the modified triggers above
    if (renderer->ModelCount() != m_lastModelCount) {
        m_lastModelCount = renderer->ModelCount();
        setSceneModified(true);
    }

    const bool sceneIdle = !m_sceneThread;
    m_saveSceneAction->setEnabled(renderer->ModelCount() > 0 && sceneIdle);
    m_saveSceneAsAction->setEnabled(renderer->ModelCount() > 0 && sceneIdle);
    m_openSceneAction->setEnabled(sceneIdle);
    m_newSceneAction->setEnabled(sceneIdle);
}

void MainWindow::setImportBusy(const QString& fileName) {
    const bool busy = !fileName.isEmpty();
    m_loadingLabel->setText(busy ? QString("Importing %1...").arg(fileName) : QString());
    m_loadingLabel->setVisible(busy);
    m_loadingBar->setVisible(busy);
    setCursor(busy ? Qt::BusyCursor : Qt::ArrowCursor);
}

// ===========================================================================
// Recent files
// ===========================================================================

void MainWindow::addRecentFile(const QString& path) {
    const QString absolute = QFileInfo(path).absoluteFilePath();
    m_recentFiles.removeAll(absolute);
    m_recentFiles.prepend(absolute);
    while (m_recentFiles.size() > kMaxRecentFiles) {
        m_recentFiles.removeLast();
    }
    rebuildRecentMenu();
}

void MainWindow::rebuildRecentMenu() {
    m_recentMenu->clear();
    for (int i = 0; i < m_recentFiles.size(); ++i) {
        const QString path = m_recentFiles[i];
        QAction* action = m_recentMenu->addAction(
            QString("&%1  %2").arg(i + 1).arg(QFileInfo(path).fileName()), this, [this, path] { importSplat(path); });
        action->setStatusTip(QDir::toNativeSeparators(path));
    }
    if (m_recentFiles.isEmpty()) {
        m_recentMenu->addAction("(none)")->setEnabled(false);
        return;
    }
    m_recentMenu->addSeparator();
    m_recentMenu->addAction("Clear Recent", this, [this] {
        m_recentFiles.clear();
        rebuildRecentMenu();
    });
}

// ===========================================================================
// Account
// ===========================================================================

void MainWindow::showSignIn() {
    if (m_backend->isSignedIn()) {
        return;
    }
    LoginDialog dialog(m_backend, this);
    if (dialog.exec() == QDialog::Accepted) {
        // Bring the user's models into view.
        if (QDockWidget* dock = qobject_cast<QDockWidget*>(m_remoteModels->parentWidget())) {
            dock->show();
            dock->raise();
        }
        statusBar()->showMessage(QString("Signed in as %1").arg(m_backend->user().email), kStatusMessageMs);
    }
}

void MainWindow::updateAccountActions() {
    const bool signedIn = m_backend->isSignedIn();
    const RemoteUser& user = m_backend->user();
    m_accountInfoAction->setText(signedIn ? QString("Signed in as %1%2").arg(user.email, user.isAdmin() ? " (admin)" : "")
                                          : QString("Not signed in"));
    m_signInAction->setEnabled(!signedIn);
    m_signOutAction->setEnabled(signedIn);
}

// ===========================================================================
// Help
// ===========================================================================

void MainWindow::showControls() {
    QMessageBox box(this);
    box.setWindowTitle("Controls");
    box.setTextFormat(Qt::RichText);
    box.setText(
        "<table cellspacing='6'>"
        "<tr><td colspan='2'><b>Viewport camera</b></td></tr>"
        "<tr><td>Right mouse drag</td><td>Orbit</td></tr>"
        "<tr><td>Left mouse drag</td><td>Pan (when not grabbing a gizmo)</td></tr>"
        "<tr><td>Mouse wheel</td><td>Zoom</td></tr>"
        "<tr><td>Home</td><td>Recenter camera</td></tr>"
        "<tr><td>Ctrl+1 / Ctrl+2</td><td>Point Cloud / Gaussian Splat</td></tr>"
        "<tr><td>Ctrl+Shift+G</td><td>Show / hide the grid (bright line every 1 unit; X red, Y green, Z blue)</td></tr>"
        + QString(m_devMode ? "<tr><td>Ctrl+Shift+R</td><td>Start / stop recording metrics (FPS, drops, splats)</td></tr>" : "") +
        "<tr><td colspan='2'><br><b>Selected model</b> (viewport focused)</td></tr>"
        "<tr><td>Q / W / E / R</td><td>Pan / Translate / Rotate / Scale tool</td></tr>"
        "<tr><td>Up / Down</td><td>Nudge along X</td></tr>"
        "<tr><td>Left / Right</td><td>Nudge along Z</td></tr>"
        "<tr><td></td><td>While a crop box is shown, the arrow keys nudge the box instead</td></tr>"
        "<tr><td>Esc</td><td>Deselect</td></tr>"
        "<tr><td>F2</td><td>Rename</td></tr>"
        "<tr><td>Backspace</td><td>Remove from the scene (the file is untouched)</td></tr>"
        "<tr><td>Ctrl+H</td><td>Hide / show</td></tr>"
        "<tr><td colspan='2'><br><b>Crop box</b></td></tr>"
        "<tr><td>Ctrl+B</td><td>Add a crop box around the selected model</td></tr>"
        "<tr><td>Enter</td><td>Apply / confirm the crop box (viewport focused)</td></tr>"
        "<tr><td>Ctrl+Shift+B</td><td>Crop box moves the splats inside it</td></tr>"
        "<tr><td colspan='2'><br><b>Editor</b></td></tr>"
        "<tr><td>Ctrl+Z / Ctrl+Y</td><td>Undo / Redo</td></tr>"
        "<tr><td>Ctrl+N</td><td>New scene</td></tr>"
        "<tr><td>Ctrl+Shift+O</td><td>Open scene (.gscene)</td></tr>"
        "<tr><td>Ctrl+S / Ctrl+Shift+S</td><td>Save scene / Save scene as</td></tr>"
        "<tr><td>Ctrl+O</td><td>Import splat (.ply)</td></tr>"
        "<tr><td>Ctrl+G</td><td>Generate a model from photos or a video</td></tr>"
        "<tr><td>Ctrl+E</td><td>Export to .glb / .obj / .ply / .stl / .splat</td></tr>"
        "<tr><td>F1</td><td>This list</td></tr>"
        "<tr><td>Ctrl+Q</td><td>Exit</td></tr>"
        "<tr><td>Drag &amp; drop</td><td>Drop .ply files onto the window to import, or a .gscene to open it</td></tr>"
        "<tr><td colspan='2'><br><b>Account</b></td></tr>"
        "<tr><td>Account &gt; Sign In</td><td>Open the models you uploaded through the web app</td></tr>"
        "</table>");
    box.exec();
}

void MainWindow::showAbout() {
    QMessageBox::about(this, "About Genesis Alpha Build",
                       QString("<h3>%1</h3>"
                               "<p>Real-world object scanning to 3D: a viewer and editor for "
                               "Gaussian-splat reconstructions.</p>"
                               "<p>Team CoDefine &mdash; GAM300/350<br>"
                               "Built with Qt %2, OpenGL and Dear ImGui.</p>")
                           .arg(kAppTitle, qVersion()));
}
