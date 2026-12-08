/*
 * SPDX-FileCopyrightText: 2014-2026 Megan Conkle <megan.conkle@kdemail.net>
 * SPDX-FileCopyrightText: 2009-2014 Graeme Gott <graeme@gottcode.org>
 * SPDX-FileCopyrightText: 2026 Nate Peterson
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileOpenEvent>
#include <QFont>
#include <QFontDialog>
#include <QGridLayout>
#include <QGuiApplication>
#include <QIODevice>
#include <QIcon>
#include <QImageReader>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMenuBar>
#include <QMimeDatabase>
#include <QMimeType>
#include <QMutexLocker>
#include <QMoveEvent>
#include <QPalette>
#include <QPushButton>
#include <QHash>
#include <QScrollBar>
#include <QScreen>
#include <QSet>
#include <QSettings>
#include <QShowEvent>
#include <QSizePolicy>
#include <QTextCursor>
#include <QStatusBar>
#include <QStyle>
#include <QTimer>
#include <QStyleFactory>
#include <QTextDocumentFragment>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWhatsThis>

#include <KAboutData>
#include <KActionCollection>
#include <KHelpMenu>
#include <KStandardAction>

#include <utility>

#include "export/exporter.h"
#include "export/exporterfactory.h"
#include "settings/fontsettingsdialog.h"
#include "settings/localedialog.h"
#include "settings/preferencesdialog.h"
#include "settings/previewoptionsdialog.h"
#include "theme/stylesheetbuilder.h"
#include "theme/themeselectiondialog.h"
#include "spelling/spellcheckdecorator.h"
#include "spelling/spellcheckdialog.h"

#include "documenttabbar.h"
#include "findreplace.h"
#include "library.h"
#include "mainwindow.h"
#include "messageboxhelper.h"
#include "windowframechrome.h"
#ifdef Q_OS_WIN32
#include "sessionrestore.h"
#endif

#define GW_MAIN_WINDOW_GEOMETRY_KEY "Window/mainWindowGeometry"
#define GW_MAIN_WINDOW_STATE_KEY "Window/mainWindowState"
#define GW_SPLITTER_GEOMETRY_KEY "Window/splitterGeometry"
#define GW_SESSION_OPEN_TABS_KEY "Session/openTabs"
#define GW_SESSION_ACTIVE_TAB_KEY "Session/activeTab"
#define GW_SESSION_WORKSPACE_PATH_KEY "Session/workspacePath"
#define GW_SESSION_TAB_PATH_KEY "filePath"
#define GW_SESSION_TAB_CURSOR_KEY "cursor"

#define MAX_RECENT_FILES (AppActions::OpenLeastRecent - AppActions::OpenMostRecent + 1)

namespace ghostwriterpp
{

namespace {
constexpr int kSidebarResizeHysteresisPx = 40;
constexpr int kResizeSettleDelayMs = 120;

QScreen *layoutPrimaryScreen()
{
    if (QScreen *s = QGuiApplication::primaryScreen()) {
        return s;
    }
    const QList<QScreen *> screens = QGuiApplication::screens();
    return screens.isEmpty() ? nullptr : screens.first();
}

int layoutScreenWidth()
{
    if (QScreen *s = layoutPrimaryScreen()) {
        return s->size().width();
    }
    return 1280;
}

int layoutScreenAvailableWidth()
{
    if (QScreen *s = layoutPrimaryScreen()) {
        return s->availableSize().width();
    }
    return layoutScreenWidth();
}

void ensureSidebarSplitterSize(QSplitter *splitter, Sidebar *sidebar, int windowWidth)
{
    if (!splitter || !sidebar || !sidebar->isVisible()) {
        return;
    }

    QList<int> sizes = splitter->sizes();
    if (sizes.size() < 3 || sizes.at(0) > 0) {
        return;
    }

    const int sidebarWidth = qMax(sidebar->minimumWidth(), windowWidth / 5);
    int remaining = qMax(2, windowWidth - sidebarWidth);
    sizes[0] = sidebarWidth;
    sizes[1] = remaining / 2;
    sizes[2] = remaining - sizes[1];
    splitter->setSizes(sizes);
}

void ensureTopLevelVisibleOnScreen(QWidget *w)
{
    if (!w || !w->isWindow()) {
        return;
    }

    Qt::WindowStates st = w->windowState();
    if (st & Qt::WindowMinimized) {
        w->setWindowState(st & ~Qt::WindowMinimized);
    }

    if (w->isMaximized() || w->isFullScreen()) {
        w->raise();
        w->activateWindow();
        return;
    }

    QRect frame = w->frameGeometry();
    if (frame.width() < 64 || frame.height() < 64) {
        const QSize cap(1200, 900);
        QSize ns = w->sizeHint().expandedTo(w->minimumSize());
        ns = ns.boundedTo(cap).expandedTo(QSize(400, 300));
        w->resize(ns);
        frame = w->frameGeometry();
    }

    for (QScreen *s : QGuiApplication::screens()) {
        if (s->availableGeometry().intersects(frame)) {
            w->raise();
            w->activateWindow();
            return;
        }
    }

    QScreen *ps = QGuiApplication::primaryScreen();
    QRect avail = ps ? ps->availableGeometry() : QRect(0, 0, 1280, 720);
    QSize sh = w->sizeHint().expandedTo(w->minimumSize()).boundedTo(avail.size());
    sh = sh.expandedTo(QSize(400, 300));
    w->setGeometry(QStyle::alignedRect(Qt::LeftToRight, Qt::AlignCenter, sh, avail));
    w->raise();
    w->activateWindow();
}

#ifndef Q_OS_WIN32
BookmarkList loadPersistedTabsFromSettings(int *activeOut)
{
    BookmarkList result;
    if (activeOut) {
        *activeOut = -1;
    }

    QSettings s;
    int count = s.beginReadArray(GW_SESSION_OPEN_TABS_KEY);
    QSet<QString> seenPaths;

    for (int i = 0; i < count; ++i) {
        s.setArrayIndex(i);
        QString path = s.value(GW_SESSION_TAB_PATH_KEY).toString();
        int cursor = s.value(GW_SESSION_TAB_CURSOR_KEY, 0).toInt();
        if (path.isEmpty()) {
            continue;
        }

        Bookmark bm(path, cursor);
        if (!bm.isValid()) {
            continue;
        }

        const QString absPath = bm.filePath();
        if (seenPaths.contains(absPath)) {
            continue;
        }
        seenPaths.insert(absPath);

        result.append(bm);
    }

    s.endArray();

    if (activeOut) {
        *activeOut = s.value(GW_SESSION_ACTIVE_TAB_KEY, -1).toInt();
    }

    return result;
}
#endif

void applyWidgetSurfacePalette(QWidget *w, const QColor &background, const QColor &foreground)
{
    if (!w) {
        return;
    }

    QPalette pal = w->palette();
    pal.setColor(QPalette::Window, background);
    pal.setColor(QPalette::Base, background);
    pal.setColor(QPalette::Text, foreground);
    w->setPalette(pal);
    w->setAutoFillBackground(true);
}
} // namespace

// Identity key for "is this file already open": resolves symlinks and ".."
// when the file exists (e.g. /var vs /private/var on macOS).
static QString absoluteFileKey(const QString &path)
{
    const QFileInfo info(path);
    const QString canonical = info.canonicalFilePath();
    return canonical.isEmpty() ? info.absoluteFilePath() : canonical;
}

// "parentFolder/file.md" so same-named files are distinguishable.
static QString fileLabelFor(const QString &filePath)
{
    const QFileInfo info(filePath);
    const QString parent = info.dir().dirName();
    return parent.isEmpty() ? info.fileName() : parent + QLatin1Char('/') + info.fileName();
}

// Tab text; untitled documents keep their display name.
static QString tabLabelFor(const MarkdownDocument *doc)
{
    return doc->filePath().isEmpty() ? doc->displayName() : fileLabelFor(doc->filePath());
}

enum SidebarTabIndex {
    FirstSidebarTab,
    FolderViewSidebarTab = FirstSidebarTab,
    WorkspaceSidebarTab,
    OutlineSidebarTab,
    SessionStatsSidebarTab,
    DocumentStatsSidebarTab,
    CheatSheetSidebarTab,
    LastSidebarTab = CheatSheetSidebarTab
};

MainWindow::MainWindow(const QString &filePath, QWidget *parent)
    : QMainWindow(parent),
      tabBar(nullptr),
      editorStack(nullptr),
      previewStack(nullptr),
      activeTabIndex(-1),
      newTabButton(nullptr),
      findReplace(nullptr),
      splitter(nullptr),
      sidebar(nullptr),
      layoutActionGroup(nullptr)
{
    const bool cliIsWorkspace = Workspace::isWorkspaceFile(filePath);
    const bool hasCliWorkspace = !filePath.isEmpty() && cliIsWorkspace;
    const bool hasCliDocument = !filePath.isEmpty() && !cliIsWorkspace;
    Bookmark fileToOpen = hasCliDocument ? Bookmark(filePath) : Bookmark();

    setAttribute(Qt::WA_DontShowOnScreen, true);

    focusModeEnabled = false;
    hemingwayModeEnabled = false;
    sidebarHiddenForResize = false;
    appSettings = AppSettings::instance();

    workspace = new Workspace(this);

#ifdef Q_OS_WIN32
    QString savedActivePath;
#else
    int savedActiveIndex = -1;
#endif
    BookmarkList persisted;
    QString restoreWorkspacePath;
    const bool restoreSession = appSettings->restoreSessionEnabled()
        && !hasCliDocument
        && !hasCliWorkspace;
    if (restoreSession) {
#ifdef Q_OS_WIN32
        QSettings settings;
        persisted = loadPersistedTabs(settings, savedActivePath);
#else
        persisted = loadPersistedTabsFromSettings(&savedActiveIndex);
#endif
        restoreWorkspacePath = QSettings().value(GW_SESSION_WORKSPACE_PATH_KEY).toString();
    }

    loadTheme();
    m_actionCollection = new KActionCollection(this);
    m_actions = new AppActions(actionCollection(), primaryIconTheme, this);

    setupGui();
    setupActions();

    // Tab bar height should match the menu bar row.
    adjustTabBarHeight();

    applyTheme();

    if (!fileToOpen.isValid() && !fileToOpen.isNull()) {
        QFile file(fileToOpen.filePath());
        if (!file.open(QIODevice::WriteOnly)) {
            fileToOpen = Bookmark();
            MessageBoxHelper::critical(this, tr("Could not create file: %1").arg(filePath), file.errorString());
        } else {
            file.close();
        }
    }

    connect(appSettings, &AppSettings::focusModeChanged, this, &MainWindow::changeFocusMode);
    connect(appSettings, &AppSettings::hideMenuBarInFullScreenChanged, this, &MainWindow::toggleHideMenuBarInFullScreen);
    connect(appSettings, &AppSettings::fileHistoryChanged, this, &MainWindow::toggleFileHistoryEnabled);
    connect(appSettings, &AppSettings::folderViewShowAllFilesChanged, this, &MainWindow::toggleFolderViewShowAllFilesEnabled);
    connect(appSettings, &AppSettings::displayTimeInFullScreenChanged, this, &MainWindow::toggleDisplayTimeInFullScreen);
    connect(appSettings, &AppSettings::editorWidthChanged, this, &MainWindow::changeEditorWidth);
    connect(appSettings, &AppSettings::interfaceStyleChanged, this, &MainWindow::changeInterfaceStyle);
    connect(appSettings, &AppSettings::editorFontChanged, this, [this](const QFont &font) {
        for (auto *tab : tabs) {
            if (tab->editor()) {
                tab->editor()->setFont(font.family(), font.pointSize());
            }
        }
    });
    connect(appSettings, &AppSettings::editorFontChanged, this, &MainWindow::applyTheme);
    connect(appSettings, &AppSettings::previewTextFontChanged, this, &MainWindow::applyTheme);
    connect(appSettings, &AppSettings::previewCodeFontChanged, this, &MainWindow::applyTheme);
    connect(appSettings, &AppSettings::focusViewChanged, this, [this](FocusView view) {
        applyFocusView(view);
        syncFocusViewActions(view);
    });

    connect(folderViewWidget, &FolderViewWidget::fileSelected, this, [this](const QString &filePath) {
        addDocumentTab(Bookmark(filePath));
    });

    connect(workspace, &Workspace::membershipChanged, this, &MainWindow::refreshWorkspaceView);
    connect(workspace, &Workspace::associationChanged, this, [this]() {
        if (auto *doc = currentDocument()) {
            updateWindowTitleForDocument(doc->displayName());
        } else {
            updateWindowTitleForDocument(QString());
        }
    });

    if (workspaceViewWidget) {
        workspaceViewWidget->setWorkspace(workspace);
        connect(workspaceViewWidget, &WorkspaceViewWidget::fileSelected, this, [this](const QString &path) {
            addDocumentTab(Bookmark(path));
        });
        connect(workspaceViewWidget, &WorkspaceViewWidget::addFilesRequested, this, &MainWindow::addFilesToWorkspace);
        connect(workspaceViewWidget, &WorkspaceViewWidget::removeSelectedRequested, this, &MainWindow::removeSelectedWorkspaceMembers);
        connect(workspaceViewWidget, &WorkspaceViewWidget::openWorkspaceRequested, this, &MainWindow::openWorkspaceFromFile);
        connect(workspaceViewWidget, &WorkspaceViewWidget::saveWorkspaceAsRequested, this, &MainWindow::saveWorkspaceAs);
    }

    qApp->installEventFilter(this);

    toggleHideMenuBarInFullScreen(appSettings->hideMenuBarInFullScreenEnabled());
    menuBarMenuActivated = false;

    if (hasCliWorkspace) {
        QString err;
        if (!workspace->load(filePath, &err)) {
            MessageBoxHelper::critical(this, tr("Could not open workspace"), err);
            workspace->clear();
        }
    } else if (!restoreWorkspacePath.isEmpty()) {
        QString err;
        if (!workspace->load(restoreWorkspacePath, &err)) {
            MessageBoxHelper::warning(this, tr("Could not restore workspace"), err);
            workspace->clear();
        }
    }

    if (hasCliDocument) {
        if (fileToOpen.isValid()) {
            addDocumentTab(fileToOpen, /*activate=*/ true);
        }
    } else if (!hasCliWorkspace) {
        for (const Bookmark &bm : std::as_const(persisted)) {
            addDocumentTab(bm, /*activate=*/ false);
        }

        if (!tabs.isEmpty()) {
#ifdef Q_OS_WIN32
            int idx = 0;
            for (int i = 0; i < tabs.size(); ++i) {
                if (!savedActivePath.isEmpty()
                    && tabs[i]->document()->filePath() == savedActivePath) {
                    idx = i;
                    break;
                }
            }
#else
            int idx = savedActiveIndex;
            if (idx < 0 || idx >= tabs.size()) {
                idx = 0;
            }
#endif
            if (tabBar->currentIndex() != idx) {
                tabBar->setCurrentIndex(idx);
            } else {
                activateTab(idx);
            }
        }
    }

    if (tabs.isEmpty()) {
        auto *seed = addDocumentTab(Bookmark(), /*activate=*/ true);
        if (seed && seed->documentManager()) {
            seed->documentManager()->createUntitled();
        }
    }

    applyFocusView(appSettings->focusView());
    syncFocusViewActions(appSettings->focusView());

    const ColorScheme colorScheme = currentColorScheme();
#ifndef Q_OS_WIN32
    HtmlPreview *activePreview = currentHtmlPreview();
#endif

    QString previewSheet = htmlPreviewStyleSheetForCurrentTheme();
    if (previewSheet.isNull()) {
        qCritical() << "Invalid HTML preview style sheet provided.";
    } else {
        for (auto *tab : tabs) {
            HtmlPreview *preview = tab->htmlPreview();
            if (!preview) {
                continue;
            }
            preview->prepareForDisplay(previewSheet,
                                       colorScheme.background,
                                       colorScheme.foreground);
#ifndef Q_OS_WIN32
            if (preview == activePreview) {
                preview->warmUpWhileHidden();
            }
#endif
        }
    }

    ensureTopLevelVisibleOnScreen(this);

#ifndef Q_OS_WIN32
    applyTheme();
#endif
    adjustEditor();
    adjustTabBarHeight();

    applyWidgetSurfacePalette(this, colorScheme.background, colorScheme.foreground);
    if (splitter) {
        applyWidgetSurfacePalette(splitter, colorScheme.background, colorScheme.foreground);
    }
    if (editorStack) {
        applyWidgetSurfacePalette(editorStack, colorScheme.background, colorScheme.foreground);
    }
    if (previewStack) {
        applyWidgetSurfacePalette(previewStack, colorScheme.background, colorScheme.foreground);
    }
    if (previewFreezePane) {
        applyWidgetSurfacePalette(previewFreezePane, colorScheme.background, colorScheme.foreground);
    }

    createWinId();
    applyDarkModeToWindowFrame(this, appSettings->darkModeEnabled());

#ifndef Q_OS_WIN32
    qApp->processEvents();
#endif

    setAttribute(Qt::WA_DontShowOnScreen, false);
    show();

    // Geometry was applied under WA_DontShowOnScreen, so resize settle may never
    // run. Apply the real width now so a restored "sidebar open" preference sticks.
    updateSidebarForWindowWidth(width());
    ensureSidebarSplitterSize(splitter, sidebar, width());

    m_constructed = true;
    for (const QString &path : std::exchange(m_pendingExternalOpens, {})) {
        openExternalPath(path);
    }
}

MainWindow::~MainWindow()
{
    if (m_resizeSettleTimer) {
        m_resizeSettleTimer->stop();
    }
    cancelLiveResize();

    qDeleteAll(tabs);
    tabs.clear();

    if (primaryIconTheme) {
        delete primaryIconTheme;
        primaryIconTheme = nullptr;
    }

    if (secondaryIconTheme) {
        delete secondaryIconTheme;
        secondaryIconTheme = nullptr;
    }
}

QSize MainWindow::sizeHint() const
{
    return QSize(800, 500);
}

void MainWindow::resizeEvent(QResizeEvent *event)
{
    if (isVisible() && !testAttribute(Qt::WA_DontShowOnScreen)) {
        scheduleResizeSettle();
    }
    QMainWindow::resizeEvent(event);
}

void MainWindow::moveEvent(QMoveEvent *event)
{
    // Chromium compositing during window drag is expensive; reuse the same
    // preview freeze + settle path as resize.
    if (isVisible() && !testAttribute(Qt::WA_DontShowOnScreen)
        && previewStack && previewStack->isVisible()) {
        scheduleResizeSettle();
    }
    QMainWindow::moveEvent(event);
}

void MainWindow::keyPressEvent(QKeyEvent *e)
{
    int key = e->key();

    switch (key) {
    case Qt::Key_Escape:
    case Qt::Key_F11:
        if (this->isFullScreen()) {
            toggleFullScreen(false);
        }
        break;
    case Qt::Key_Alt:
        if (this->isFullScreen() && appSettings->hideMenuBarInFullScreenEnabled()) {
            if (!this->menuBar()->isVisible()) {
                this->menuBar()->show();
            } else {
                this->menuBar()->hide();
            }
        }
        break;
    case Qt::Key_Tab:
        if (findReplace->isVisible() && findReplace->hasFocus()) {
            findReplace->keyPressEvent(e);
            return;
        }
        break;
    default:
        break;
    }

    QMainWindow::keyPressEvent(e);
}

bool MainWindow::eventFilter(QObject *obj, QEvent *event)
{
    // macOS delivers Finder double-clicks, Dock drops and `open` as
    // QFileOpenEvent on qApp, not as argv.
    if (obj == qApp && event->type() == QEvent::FileOpen) {
        const QString path = static_cast<QFileOpenEvent *>(event)->file();
        if (m_constructed) {
            openExternalPath(path);
        } else {
            m_pendingExternalOpens << path;
        }
        return true;
    }

    if (this->isFullScreen() && appSettings->hideMenuBarInFullScreenEnabled()) {
        if ((this->menuBar() == obj)
                && (QEvent::Leave == event->type())
                && !menuBarMenuActivated) {
            this->menuBar()->hide();
        } else if (QEvent::MouseMove == event->type()) {
            QMouseEvent *mouseEvent = static_cast<QMouseEvent *>(event);

            if ((mouseEvent->globalPosition().y() <= 0) && !this->menuBar()->isVisible()) {
                this->menuBar()->show();
            }
        } else if ((this == obj)
                && (((QEvent::Leave == event->type()) && !menuBarMenuActivated)
                    || (QEvent::WindowDeactivate == event->type()))) {
            this->menuBar()->hide();
        }
    }

    return false;
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    // Save prompts only - do not call DocumentManager::close(), which clears
    // each tab; persistOpenTabs() must still see file paths on quit.
    for (int i = tabs.size() - 1; i >= 0; --i) {
        if (!tabs[i]->documentManager()->prepareApplicationQuit()) {
            event->ignore();
            return;
        }
    }

    event->accept();
    this->quitApplication();
}

void MainWindow::showEvent(QShowEvent *event)
{
    QMainWindow::showEvent(event);
    applyDarkModeToWindowFrame(this, appSettings->darkModeEnabled());
}

void MainWindow::changeEvent(QEvent *event)
{
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::ActivationChange && !isActiveWindow()) {
        autoSaveCurrentDocumentOnFocusChange();
    }
    if (event->type() == QEvent::WindowStateChange) {
        applyDarkModeToWindowFrame(this, appSettings->darkModeEnabled());
    }
}

void MainWindow::quitApplication()
{
    cancelLiveResize();

    persistOpenTabs();
    appSettings->store();

    QSettings windowSettings;

    windowSettings.setValue(GW_MAIN_WINDOW_GEOMETRY_KEY, saveGeometry());
    windowSettings.setValue(GW_MAIN_WINDOW_STATE_KEY, saveState());
    windowSettings.setValue(GW_SPLITTER_GEOMETRY_KEY, splitter->saveState());
    windowSettings.sync();

    for (auto *tab : tabs) {
        if (tab->editor()) {
            tab->editor()->document()->disconnect();
            tab->editor()->disconnect();
        }
        if (tab->htmlPreview()) {
            tab->htmlPreview()->disconnect();
        }
    }

    for (auto *tab : tabs) {
        HtmlPreview *preview = tab->htmlPreview();
        if (preview) {
            previewStack->removeWidget(preview);
            tab->releaseHtmlPreview();
        }
    }

    StyleSheetBuilder::clearCache();

    qApp->quit();
}

void MainWindow::changeTheme()
{
    ThemeSelectionDialog *themeDialog = new ThemeSelectionDialog(theme.name(), appSettings->darkModeEnabled(), this);
    themeDialog->setAttribute(Qt::WA_DeleteOnClose);

    this->connect(themeDialog, &ThemeSelectionDialog::finished, themeDialog, [this, themeDialog](int result) {
        Q_UNUSED(result)
        this->theme = themeDialog->theme();
        applyTheme();
    });

    themeDialog->open();
}

void MainWindow::openPreferencesDialog()
{
    PreferencesDialog *preferencesDialog = new PreferencesDialog(this);
    preferencesDialog->setAttribute(Qt::WA_DeleteOnClose);
    preferencesDialog->show();
}

void MainWindow::toggleHemingwayMode(bool checked)
{
    hemingwayModeEnabled = checked;

    for (auto *tab : tabs) {
        if (tab->editor()) {
            tab->editor()->setHemingWayModeEnabled(checked);
        }
    }
}

void MainWindow::toggleFocusMode(bool checked)
{
    this->focusModeEnabled = checked;

    const FocusMode mode = checked ? appSettings->focusMode() : FocusModeDisabled;

    for (auto *tab : tabs) {
        if (tab->editor()) {
            tab->editor()->setFocusMode(mode);
        }
    }

    if (checked) {
        sidebar->setVisible(false);
        sidebar->setAutoHideEnabled(true);
    } else if (!this->sidebarHiddenForResize && this->appSettings->sidebarVisible()) {
        sidebar->setAutoHideEnabled(false);
        sidebar->setVisible(true);
    }
}

void MainWindow::toggleFullScreen(bool checked)
{
    static bool lastStateWasMaximized = false;

    if (this->isFullScreen() || !checked) {
        if (appSettings->displayTimeInFullScreenEnabled()) {
            timeIndicator->hide();
        }

        if (lastStateWasMaximized) {
            showMaximized();
        } else {
            showNormal();
        }

        if (appSettings->hideMenuBarInFullScreenEnabled()) {
            this->menuBar()->show();
        }
    } else {
        if (appSettings->displayTimeInFullScreenEnabled()) {
            timeIndicator->show();
        }

        lastStateWasMaximized = this->isMaximized();

        showFullScreen();

        if (appSettings->hideMenuBarInFullScreenEnabled()) {
            this->menuBar()->hide();
        }
    }
}

void MainWindow::toggleHideMenuBarInFullScreen(bool checked)
{
    if (this->isFullScreen()) {
        if (checked) {
            this->menuBar()->hide();
        } else {
            this->menuBar()->show();
        }
    }
}

void MainWindow::toggleFileHistoryEnabled(bool checked)
{
    if (!checked) {
        this->clearRecentFileHistory();
    }

    for (auto *tab : tabs) {
        tab->documentManager()->setFileHistoryEnabled(checked);
    }
}

void MainWindow::toggleFolderViewShowAllFilesEnabled(bool checked)
{
    if (folderViewWidget != nullptr) {
        folderViewWidget->setShowAllFiles(checked);
    }
}

void MainWindow::toggleDisplayTimeInFullScreen(bool checked)
{
    if (this->isFullScreen()) {
        if (checked) {
            this->timeIndicator->show();
        } else {
            this->timeIndicator->hide();
        }
    }
}

void MainWindow::changeEditorWidth(EditorWidth editorWidth)
{
    for (auto *tab : tabs) {
        if (tab->editor()) {
            tab->editor()->setEditorWidth(editorWidth);
        }
    }

    adjustEditor();

    QString previewSheet = htmlPreviewStyleSheetForCurrentTheme();
    if (!previewSheet.isNull()) {
        applyHtmlPreviewStyleSheetToAllTabs(previewSheet);
    }
}

void MainWindow::changeInterfaceStyle(InterfaceStyle style)
{
    Q_UNUSED(style);

    applyTheme();
}

void MainWindow::showQuickReferenceGuide()
{
    QDesktopServices::openUrl(QUrl("https://ghostwriter.kde.org/documentation"));
}

void MainWindow::changeFocusMode(FocusMode focusMode)
{
    for (auto *tab : tabs) {
        if (tab->editor() && tab->editor()->focusMode() != FocusModeDisabled) {
            tab->editor()->setFocusMode(focusMode);
        }
    }
}

void MainWindow::refreshRecentFiles()
{
    if (appSettings->fileHistoryEnabled()) {
        Library library;
        BookmarkList recentFiles = library.recentFiles(MAX_RECENT_FILES);

        for (int i = 0; i < recentFilesActions.size(); i++) {
            QAction *action = recentFilesActions.at(i);

            if (i < recentFiles.size()) {
                QString path = recentFiles.at(i).filePath();
                action->setText(path);
                action->setData(path);
                action->setVisible(true);
            } else {
                action->setText("");
                action->setData(QVariant());
                action->setVisible(false);
            }
        }

        appAction(AppActions::ReopenLastClosed)->setEnabled(!recentFiles.isEmpty());
    } else {
        appAction(AppActions::ReopenLastClosed)->setEnabled(false);
    }

    refreshFilesList();
}

void MainWindow::clearRecentFileHistory()
{
    Library library;
    library.clearHistory();

    for (auto action : recentFilesActions) {
        action->setText("");
        action->setData(QVariant());
        action->setVisible(false);
    }

    refreshFilesList();
}

void MainWindow::changeDocumentDisplayName(const QString &displayName)
{
    updateWindowTitleForDocument(displayName);

    const MarkdownDocument *doc = currentDocument();
    filePathIndicator->setText(doc ? QDir::toNativeSeparators(doc->filePath()) : QString());

    auto *dm = currentDocumentManager();
    if (dm && dm->document()->isModified()) {
        setWindowModified(!appSettings->autoSaveEnabled());
    } else {
        setWindowModified(false);
    }

    if (activeTabIndex >= 0) {
        updateTabLabel(activeTabIndex);
    }
}

void MainWindow::updateWindowTitleForDocument(const QString &displayName)
{
    const QString appCaption = []()
    {
        const QString d = QGuiApplication::applicationDisplayName();
        return d.isEmpty() ? QStringLiteral("ghostwriter++") : d;
    }();

    const QString workspaceName = (workspace && workspace->isAssociated())
        ? workspace->displayName()
        : QString();

    if (displayName.isEmpty() && workspaceName.isEmpty()) {
        setWindowTitle(appCaption);
    } else if (displayName.isEmpty()) {
        setWindowTitle(workspaceName + QStringLiteral(" - ") + appCaption);
    } else if (workspaceName.isEmpty()) {
        setWindowTitle(displayName + QStringLiteral("[*] - ") + appCaption);
    } else {
        setWindowTitle(displayName + QStringLiteral("[*] - ") + workspaceName
                       + QStringLiteral(" - ") + appCaption);
    }
}

void MainWindow::onOperationStarted(const QString &description)
{
    if (!description.isNull()) {
        statusIndicator->setText(description);
    }

    filePathIndicator->hide();
    statusIndicator->show();
    this->update();
    qApp->processEvents();
}

void MainWindow::onOperationFinished()
{
    statusIndicator->setText(QString());
    filePathIndicator->show();
    statusIndicator->hide();
    this->update();
    qApp->processEvents();
}

void MainWindow::changeFont()
{
    FontSettingsDialog dialog(this);
    dialog.exec();
}

void MainWindow::onFontSizeChanged(int size)
{
    if (!currentEditor()) {
        return;
    }

    QFont font = appSettings->editorFont();
    font.setPointSize(size);
    appSettings->setEditorFont(font);
}

void MainWindow::onSetLocale()
{
    LocaleDialog *dialog = new LocaleDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
}

void MainWindow::copyHtml()
{
    Exporter *htmlExporter = appSettings->currentHtmlExporter();
    auto *editor = currentEditor();

    if (nullptr != htmlExporter && nullptr != editor) {
        QTextCursor c = editor->textCursor();
        QString markdownText;
        QString html;

        if (c.hasSelection()) {
            markdownText = c.selection().toPlainText();
        } else {
            markdownText = editor->toPlainText();
        }

        {
            QMutexLocker locker(&htmlExporter->operationMutex());
            htmlExporter->exportToHtml(markdownText, html);
        }

        QClipboard *clipboard = QApplication::clipboard();
        clipboard->setText(html);
    }
}

void MainWindow::showPreviewOptions()
{
    PreviewOptionsDialog *dialog = new PreviewOptionsDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setModal(false);
    dialog->show();
}

void MainWindow::onAboutToHideMenuBarMenu()
{
    menuBarMenuActivated = false;

    if (!this->menuBar()->underMouse()
            && this->isFullScreen()
            && appSettings->hideMenuBarInFullScreenEnabled()
            && this->menuBar()->isVisible()) {
        this->menuBar()->hide();
    }
}

void MainWindow::onAboutToShowMenuBarMenu()
{
    menuBarMenuActivated = true;

    if (this->isFullScreen()
            && appSettings->hideMenuBarInFullScreenEnabled()
            && !this->menuBar()->isVisible()) {
        this->menuBar()->show();
    }
}

void MainWindow::onSidebarVisibilityChanged(bool visible)
{
    if (!visible && currentEditor()) {
        currentEditor()->setFocus();
    }

    this->adjustEditor();
}

void MainWindow::toggleSidebarVisible(bool visible)
{
    this->appSettings->setSidebarVisible(visible);

    const int threshold = layoutScreenWidth() / 2;
    if (visible && width() >= threshold - kSidebarResizeHysteresisPx) {
        sidebarHiddenForResize = false;
    }

    if (!this->sidebarHiddenForResize
            && !this->focusModeEnabled
            && this->appSettings->sidebarVisible()) {
        sidebar->setAutoHideEnabled(false);
    }
    else {
        sidebar->setAutoHideEnabled(true);
    }

    this->sidebar->setVisible(visible);
    if (visible) {
        ensureSidebarSplitterSize(splitter, sidebar, width());
    }
    this->sidebar->setFocus();
    adjustEditor();
}

KActionCollection *MainWindow::actionCollection() const
{
    return m_actionCollection;
}

QMenu *MainWindow::addMenuBarMenu(const QString &name)
{
    QMenu *menu = new QMenu(name, this);
    connect(menu, &QMenu::aboutToShow, this, &MainWindow::onAboutToShowMenuBarMenu);
    connect(menu, &QMenu::aboutToHide, this, &MainWindow::onAboutToHideMenuBarMenu);
    menuBar()->addMenu(menu);

    return menu;
}

QAction *MainWindow::appAction(AppActions::ActionType actionType) const
{
    auto action = m_actions->get(actionType);

    if (nullptr == action) {
        qCritical() << "Unknown action type:" << actionType;
    }

    return action;
}

DocumentTab *MainWindow::currentTab() const
{
    if (activeTabIndex < 0 || activeTabIndex >= tabs.size()) {
        return nullptr;
    }
    return tabs[activeTabIndex];
}

MarkdownEditor *MainWindow::currentEditor() const
{
    return currentTab() ? currentTab()->editor() : nullptr;
}

MarkdownDocument *MainWindow::currentDocument() const
{
    return currentTab() ? currentTab()->document() : nullptr;
}

DocumentManager *MainWindow::currentDocumentManager() const
{
    return currentTab() ? currentTab()->documentManager() : nullptr;
}

HtmlPreview *MainWindow::currentHtmlPreview() const
{
    return currentTab() ? currentTab()->htmlPreview() : nullptr;
}

DocumentStatistics *MainWindow::currentDocumentStats() const
{
    return currentTab() ? currentTab()->documentStats() : nullptr;
}

DocumentTab *MainWindow::addDocumentTab(const Bookmark &location, bool activate)
{
    if (location.isValid()) {
        const QString absPath = absoluteFileKey(location.filePath());
        for (int i = 0; i < tabs.size(); ++i) {
            MarkdownDocument *doc = tabs[i]->document();
            if (!doc || doc->isNew()) {
                continue;
            }
            if (absoluteFileKey(doc->filePath()) != absPath) {
                continue;
            }

            if (MarkdownEditor *ed = tabs[i]->editor()) {
                if (location.cursorPosition() >= 0) {
                    QTextDocument *qdoc = ed->document();
                    int maxPos = qMax(0, qdoc->characterCount() - 1);
                    int pos = qBound(0, location.cursorPosition(), maxPos);
                    QTextCursor cur = ed->textCursor();
                    cur.setPosition(pos);
                    ed->setTextCursor(cur);
                }
            }
            if (activate) {
                tabBar->setCurrentIndex(i);
            }
            maybeAddPathToWorkspace(absPath);
            return tabs[i];
        }
    }

    auto *tab = new DocumentTab(currentColorScheme(), this, this);
#ifdef Q_OS_WIN32
    tab->spelling()->setErrorColor(currentColorScheme().error);
#endif
    tabs.append(tab);

    cancelLiveResize();

    auto *editor = tab->editor();
    editor->setMinimumWidth(0.1 * layoutScreenWidth());
    editor->setHemingWayModeEnabled(hemingwayModeEnabled);

    if (focusModeEnabled) {
        editor->setFocusMode(appSettings->focusMode());
    }

    auto *preview = tab->htmlPreview();
    preview->setMinimumWidth(0.1 * layoutScreenWidth());

    editorStack->addWidget(editor);
    previewStack->addWidget(preview);

    int tabIndex = tabBar->addTab(tabLabelFor(tab->document()));
    tabBar->setTabToolTip(tabIndex, tab->document()->displayName());

    connect(editor, &MarkdownEditor::fontSizeChanged, this, &MainWindow::onFontSizeChanged);
    connect(tab->documentManager(), &DocumentManager::documentDisplayNameChanged, this, [this, tab](const QString &) {
        int idx = tabs.indexOf(tab);
        if (idx >= 0) {
            updateTabLabel(idx);
        }
    });
    connect(tab->documentManager(), &DocumentManager::documentModifiedChanged, this, [this, tab](bool) {
        int idx = tabs.indexOf(tab);
        if (idx >= 0) {
            updateTabLabel(idx);
        }
    });

    if (activate) {
        tabBar->setCurrentIndex(tabIndex);
    }

    if (location.isValid()) {
        tab->documentManager()->openFileAt(location);
        maybeAddPathToWorkspace(location.filePath());
    }

    if (isVisible()) {
        const ColorScheme colorScheme = currentColorScheme();
        QString previewSheet = htmlPreviewStyleSheetForCurrentTheme();
        if (previewSheet.isNull()) {
            qCritical() << "Invalid HTML preview style sheet provided.";
        } else {
            preview->prepareForDisplay(previewSheet,
                                       colorScheme.background,
                                       colorScheme.foreground);
            preview->updatePreview();
        }
    }

    refreshFilesList();
    return tab;
}

void MainWindow::activateTab(int index)
{
    if (index < 0 || index >= tabs.size()) {
        return;
    }

    autoSaveCurrentDocumentOnFocusChange();
    cancelLiveResize();

    activeTabIndex = index;
    auto *tab = tabs[index];

    editorStack->setCurrentWidget(tab->editor());
    if (HtmlPreview *preview = tab->htmlPreview()) {
        if (previewStack->indexOf(preview) >= 0) {
            previewStack->setCurrentWidget(preview);
        }
        preview->flushDeferredPreviewUpdate();
    }

    wireActiveTab();

    if (tab->editor()) {
        setFocusProxy(tab->editor());
        tab->editor()->setFocus();
    }

    adjustEditor();
    refreshFilesList();
}

bool MainWindow::closeTabAt(int index)
{
    if (index < 0 || index >= tabs.size()) {
        return false;
    }

    cancelLiveResize();

    auto *tab = tabs[index];
    bool wasActive = (index == activeTabIndex);

    if (!tab->documentManager()->confirmTabRemoval(wasActive)) {
        return false;
    }

    // Never-tabless policy: if this is the last tab, spawn a fresh untitled
    // replacement BEFORE tearing down, so the stacks never go empty and we
    // do not trip the wireActiveTab(nullptr) path. Activating the new tab
    // makes the old one non-active, so the rest of the teardown is a plain
    // non-active removal.
    if (tabs.size() == 1) {
        auto *replacement = addDocumentTab(Bookmark(), /*activate=*/ true);
        if (replacement && replacement->documentManager()) {
            replacement->documentManager()->createUntitled();
        }
        wasActive = false; // the new replacement is active now, not the old tab
    }

    detachActiveTab(wasActive);
    removeTabWidgets(tab, index);
    tab->deleteLater();

    if (tabs.isEmpty()) {
        // Defensive - never-tabless policy should prevent this, but keep the
        // stacks showing empty panes if something odd happens.
        activeTabIndex = -1;
        editorStack->setCurrentWidget(editorEmptyPane);
        previewStack->setCurrentWidget(previewEmptyPane);
        adjustEditor();
        return true;
    }

    int newIndex = qBound(0,
                          wasActive ? qMin(index, tabs.size() - 1) : activeTabIndex,
                          tabs.size() - 1);

    if (tabBar->currentIndex() != newIndex) {
        tabBar->setCurrentIndex(newIndex);
    } else if (activeTabIndex != newIndex) {
        activateTab(newIndex);
    }

    return true;
}

void MainWindow::detachActiveTab(bool wasActive)
{
    if (!wasActive) {
        return;
    }

    for (const auto &c : std::as_const(perTabConnections)) {
        QObject::disconnect(c);
    }
    perTabConnections.clear();

    setFocusProxy(nullptr);

    if (outlineWidget) {
        outlineWidget->setEditor(nullptr);
    }
    if (findReplace) {
        findReplace->setEditor(nullptr);
    }
    activeTabIndex = -1;
}

void MainWindow::removeTabWidgets(DocumentTab *tab, int index)
{
    if (!tab) {
        return;
    }

    tabs.removeAt(index);

    if (tab->editor()) {
        editorStack->removeWidget(tab->editor());
    }
    if (tab->htmlPreview()) {
        resetPreviewLiveResizeState(tab->htmlPreview());
        HtmlPreview *preview = tab->htmlPreview();
        if (previewStack->indexOf(preview) >= 0) {
            previewStack->removeWidget(preview);
        }
    }

    tabBar->blockSignals(true);
    tabBar->removeTab(index);
    tabBar->blockSignals(false);

    if (activeTabIndex >= 0 && index < activeTabIndex) {
        activeTabIndex--;
    }

    refreshFilesList();
}

void MainWindow::wireActiveTab()
{
    for (const auto &c : std::as_const(perTabConnections)) {
        QObject::disconnect(c);
    }
    perTabConnections.clear();

    auto *tab = currentTab();

    if (!tab) {
        outlineWidget->setEditor(nullptr);
        findReplace->setEditor(nullptr);
        setFocusProxy(nullptr);
        changeDocumentDisplayName(QString());
        setWindowModified(false);
        documentStatsWidget->setWordCount(0);
        documentStatsWidget->setCharacterCount(0);
        documentStatsWidget->setSentenceCount(0);
        documentStatsWidget->setParagraphCount(0);
        documentStatsWidget->setPageCount(0);
        documentStatsWidget->setReadingTime(0);
        documentStatsWidget->setComplexWords(0);
        documentStatsWidget->setLixReadingEase(0);
        documentStatsWidget->setReadabilityIndex(0);
        sessionStats->startNewSession(0);
        return;
    }

    auto *editor = tab->editor();
    auto *dm = tab->documentManager();
    auto *stats = tab->documentStats();
    auto *preview = tab->htmlPreview();

    perTabConnections << connect(dm, &DocumentManager::documentDisplayNameChanged, this, &MainWindow::changeDocumentDisplayName);
    perTabConnections << connect(dm, &DocumentManager::documentModifiedChanged, this, &MainWindow::setWindowModified);
    perTabConnections << connect(dm, &DocumentManager::operationStarted, this, &MainWindow::onOperationStarted);
    perTabConnections << connect(dm, &DocumentManager::operationUpdate, this, &MainWindow::onOperationStarted);
    perTabConnections << connect(dm, &DocumentManager::operationFinished, this, &MainWindow::onOperationFinished);
    perTabConnections << connect(dm, &DocumentManager::sessionHistoryChanged, this, &MainWindow::refreshRecentFiles);

    perTabConnections << connect(dm, &DocumentManager::documentLoaded, this, [this]() {
        if (auto *st = currentDocumentStats()) {
            sessionStats->startNewSession(st->wordCount());
        }
        refreshRecentFiles();
        if (folderViewWidget && currentDocument()) {
            folderViewWidget->reloadFolderViewFromPath(currentDocument()->filePath(), appSettings->folderViewShowAllFilesEnabled());
        }
        if (currentDocument() && !currentDocument()->isNew()) {
            maybeAddPathToWorkspace(currentDocument()->filePath());
        }
    });

    perTabConnections << connect(dm, &DocumentManager::documentClosed, this, [this]() {
        sessionStats->startNewSession(0);
    });

    perTabConnections << connect(stats, &DocumentStatistics::wordCountChanged, documentStatsWidget, &DocumentStatisticsWidget::setWordCount);
    perTabConnections << connect(stats, &DocumentStatistics::characterCountChanged, documentStatsWidget, &DocumentStatisticsWidget::setCharacterCount);
    perTabConnections << connect(stats, &DocumentStatistics::sentenceCountChanged, documentStatsWidget, &DocumentStatisticsWidget::setSentenceCount);
    perTabConnections << connect(stats, &DocumentStatistics::paragraphCountChanged, documentStatsWidget, &DocumentStatisticsWidget::setParagraphCount);
    perTabConnections << connect(stats, &DocumentStatistics::pageCountChanged, documentStatsWidget, &DocumentStatisticsWidget::setPageCount);
    perTabConnections << connect(stats, &DocumentStatistics::complexWordsChanged, documentStatsWidget, &DocumentStatisticsWidget::setComplexWords);
    perTabConnections << connect(stats, &DocumentStatistics::readingTimeChanged, documentStatsWidget, &DocumentStatisticsWidget::setReadingTime);
    perTabConnections << connect(stats, &DocumentStatistics::lixReadingEaseChanged, documentStatsWidget, &DocumentStatisticsWidget::setLixReadingEase);
    perTabConnections << connect(stats, &DocumentStatistics::readabilityIndexChanged, documentStatsWidget, &DocumentStatisticsWidget::setReadabilityIndex);

    // Seed the sidebar stats widget with the new tab's current values.
    documentStatsWidget->setWordCount(stats->wordCount());
    documentStatsWidget->setCharacterCount(stats->characterCount());
    documentStatsWidget->setSentenceCount(stats->sentenceCount());
    documentStatsWidget->setParagraphCount(stats->paragraphCount());
    documentStatsWidget->setPageCount(stats->pageCount());
    documentStatsWidget->setReadingTime(stats->readingTime());

    perTabConnections << connect(stats, &DocumentStatistics::totalWordCountChanged, sessionStats, &SessionStatistics::onDocumentWordCountChanged);
    perTabConnections << connect(editor, &MarkdownEditor::typingPaused, sessionStats, &SessionStatistics::onTypingPaused);
    perTabConnections << connect(editor, &MarkdownEditor::typingResumed, sessionStats, &SessionStatistics::onTypingResumed);

    outlineWidget->setEditor(editor);
    perTabConnections << connect(outlineWidget, &OutlineWidget::headingNumberNavigated, preview, &HtmlPreview::navigateToHeading);

    findReplace->setEditor(editor);

    // Push current title/modified state into the window chrome.
    changeDocumentDisplayName(tab->document()->displayName());
    setWindowModified(tab->document()->isModified() && !appSettings->autoSaveEnabled());

    sessionStats->startNewSession(stats->wordCount());
}

void MainWindow::persistOpenTabs()
{
    if (!appSettings->restoreSessionEnabled()) {
        return;
    }

    QSettings s;
    s.remove(GW_SESSION_OPEN_TABS_KEY);

    s.beginWriteArray(GW_SESSION_OPEN_TABS_KEY);
    int written = 0;
    int activeOut = -1;
    QHash<QString, int> pathToWrittenIndex;

    for (int i = 0; i < tabs.size(); ++i) {
        auto *tab = tabs[i];
        if (!tab) continue;

        auto *doc = tab->document();
        auto *editor = tab->editor();
        if (!doc || !editor) continue;
        if (doc->isNew() || doc->filePath().isEmpty()) continue;

        const QString absPath = absoluteFileKey(doc->filePath());
        if (pathToWrittenIndex.contains(absPath)) {
            if (i == activeTabIndex) {
                activeOut = pathToWrittenIndex.value(absPath);
            }
            continue;
        }

        s.setArrayIndex(written);
        s.setValue(GW_SESSION_TAB_PATH_KEY, doc->filePath());
        s.setValue(GW_SESSION_TAB_CURSOR_KEY, editor->textCursor().position());

        pathToWrittenIndex.insert(absPath, written);
        if (i == activeTabIndex) {
            activeOut = written;
        }

        ++written;
    }

    s.endArray();
    s.setValue(GW_SESSION_ACTIVE_TAB_KEY, activeOut);

    if (workspace && workspace->isAssociated()) {
        s.setValue(GW_SESSION_WORKSPACE_PATH_KEY, workspace->filePath());
    } else {
        s.remove(GW_SESSION_WORKSPACE_PATH_KEY);
    }
}

void MainWindow::openPath(const QString &path)
{
    if (Workspace::isWorkspaceFile(path)) {
        openWorkspaceAtPath(path, /*replaceTabs=*/ true);
    } else {
        addDocumentTab(Bookmark(path));
    }
}

void MainWindow::openRecentFile(const QString &path)
{
    // The history entry carries the last cursor position.
    Bookmark location = Library().lookup(path);
    if (location.isNull()) {
        location = Bookmark(path);
    }

    addDocumentTab(location);
    refreshRecentFiles();
}

void MainWindow::refreshFilesList()
{
    if (!filesViewWidget || !filesViewWidget->isListMode()) {
        return;
    }

    QList<FilesViewWidget::Entry> open;
    QSet<QString> openKeys;
    for (int i = 0; i < tabs.size(); ++i) {
        const MarkdownDocument *doc = tabs[i]->document();
        open.append({tabLabelFor(doc), doc->filePath(), i == activeTabIndex});
        if (!doc->filePath().isEmpty()) {
            openKeys.insert(absoluteFileKey(doc->filePath()));
        }
    }

    QList<FilesViewWidget::Entry> recent;
    if (appSettings->fileHistoryEnabled()) {
        const BookmarkList history = Library().recentFiles();
        for (const Bookmark &bm : history) {
            if (!openKeys.contains(absoluteFileKey(bm.filePath()))) {
                recent.append({fileLabelFor(bm.filePath()), bm.filePath(), false});
            }
        }
    }

    filesViewWidget->setEntries(open, recent);
}

void MainWindow::openExternalPath(const QString &path)
{
    if (!path.isEmpty()) {
        openExternalFile(path);
    }

    if (isMinimized()) {
        showNormal();
    }
    raise();
    activateWindow();
}

void MainWindow::openExternalFile(const QString &path)
{
    // Same as a command-line launch: a missing file is created empty.
    if (!QFileInfo::exists(path)) {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) {
            MessageBoxHelper::critical(this, tr("Could not create file: %1").arg(path), file.errorString());
            return;
        }
    }

    // A lone, empty, unmodified Untitled tab is the startup seed; replace it
    // rather than leaving "Untitled | file.md" (TextEdit behaviour).
    DocumentTab *seed = nullptr;
    if (tabs.size() == 1) {
        MarkdownDocument *doc = tabs[0]->document();
        if (doc && doc->isNew() && !doc->isModified() && doc->isEmpty()) {
            seed = tabs[0];
        }
    }

    openPath(path);

    if (seed && tabs.size() > 1) {
        const int seedIndex = tabs.indexOf(seed);
        if (seedIndex >= 0) {
            closeTabAt(seedIndex);
        }
    }
}

void MainWindow::openWorkspaceFromFile()
{
    QString startDir;
    if (workspace && workspace->isAssociated()) {
        startDir = QFileInfo(workspace->filePath()).absolutePath();
    } else if (currentDocument() && !currentDocument()->filePath().isEmpty()) {
        startDir = QFileInfo(currentDocument()->filePath()).absolutePath();
    }

    const QString path = QFileDialog::getOpenFileName(
        this,
        tr("Open Workspace from File"),
        startDir,
        Workspace::fileDialogFilter());

    if (!path.isEmpty()) {
        openWorkspaceAtPath(path, /*replaceTabs=*/ true);
    }
}

void MainWindow::saveWorkspaceAs()
{
    if (!workspace) {
        return;
    }

    const bool wasAssociated = workspace->isAssociated();
    if (!wasAssociated) {
        workspace->setMembers(currentSavedFilePaths());
    }

    QString startDir;
    if (wasAssociated) {
        startDir = QFileInfo(workspace->filePath()).absolutePath();
    } else if (currentDocument() && !currentDocument()->filePath().isEmpty()) {
        startDir = QFileInfo(currentDocument()->filePath()).absolutePath();
    }

    QString path = QFileDialog::getSaveFileName(
        this,
        tr("Save Workspace As"),
        startDir,
        Workspace::fileDialogFilter());

    if (path.isEmpty()) {
        if (!wasAssociated) {
            workspace->clear();
        }
        return;
    }

    if (!Workspace::isWorkspaceFile(path)) {
        path += QLatin1String(".ghpp-workspace");
    }

    QString err;
    if (!workspace->saveAs(path, &err)) {
        if (!wasAssociated) {
            workspace->clear();
        }
        MessageBoxHelper::critical(this, tr("Could not save workspace"), err);
        return;
    }
}

bool MainWindow::openWorkspaceAtPath(const QString &path, bool replaceTabs)
{
    if (!workspace) {
        return false;
    }

    Workspace probe;
    QString err;
    if (!probe.load(path, &err)) {
        MessageBoxHelper::critical(this, tr("Could not open workspace"), err);
        return false;
    }

    if (replaceTabs && !closeAllTabsForWorkspaceSwitch()) {
        return false;
    }

    workspace->copyStateFrom(probe);
    return true;
}

bool MainWindow::closeAllTabsForWorkspaceSwitch()
{
    for (DocumentTab *tab : std::as_const(tabs)) {
        if (!tab || !tab->documentManager()) {
            continue;
        }
        if (!tab->documentManager()->prepareApplicationQuit()) {
            return false;
        }
    }

    while (tabs.size() > 1) {
        if (!closeTabAt(tabs.size() - 1)) {
            return false;
        }
    }

    if (!tabs.isEmpty()) {
        if (!closeTabAt(0)) {
            return false;
        }
    } else {
        auto *seed = addDocumentTab(Bookmark(), /*activate=*/ true);
        if (seed && seed->documentManager()) {
            seed->documentManager()->createUntitled();
        }
    }

    return true;
}

void MainWindow::maybeAddPathToWorkspace(const QString &filePath)
{
    if (!workspace || !workspace->isAssociated()) {
        return;
    }
    if (filePath.isEmpty() || Workspace::isWorkspaceFile(filePath)) {
        return;
    }
    if (workspace->contains(filePath)) {
        return;
    }

    QString err;
    if (!workspace->addMember(filePath, &err)) {
        MessageBoxHelper::warning(this, tr("Could not update workspace"), err);
    }
}

void MainWindow::addFilesToWorkspace()
{
    if (!workspace || !workspace->isAssociated()) {
        return;
    }

    QString startDir = QFileInfo(workspace->filePath()).absolutePath();
    const QStringList paths = QFileDialog::getOpenFileNames(
        this,
        tr("Add Files to Workspace"),
        startDir,
        tr("Markdown files (*.md *.markdown *.mdown *.mkd *.mkdn *.txt);;All files (*)"));

    for (const QString &path : paths) {
        maybeAddPathToWorkspace(path);
    }
}

void MainWindow::removeSelectedWorkspaceMembers()
{
    if (!workspace || !workspaceViewWidget || !workspace->isAssociated()) {
        return;
    }

    const QStringList selected = workspaceViewWidget->selectedMemberPaths();
    for (const QString &path : selected) {
        QString err;
        if (!workspace->removeMember(path, &err)) {
            MessageBoxHelper::warning(this, tr("Could not update workspace"), err);
            break;
        }
    }
}

QStringList MainWindow::currentSavedFilePaths() const
{
    QStringList paths;
    QSet<QString> seen;
    for (DocumentTab *tab : tabs) {
        if (!tab || !tab->document()) {
            continue;
        }
        MarkdownDocument *doc = tab->document();
        if (doc->isNew() || doc->filePath().isEmpty()) {
            continue;
        }
        const QString abs = absoluteFileKey(doc->filePath());
        if (seen.contains(abs)) {
            continue;
        }
        seen.insert(abs);
        paths.append(QFileInfo(doc->filePath()).absoluteFilePath());
    }
    return paths;
}

void MainWindow::refreshWorkspaceView()
{
    if (workspaceViewWidget) {
        workspaceViewWidget->refresh();
    }
}

void MainWindow::updateTabLabel(int index)
{
    if (index < 0 || index >= tabs.size() || !tabBar) {
        return;
    }

    auto *tab = tabs[index];
    QString name = tabLabelFor(tab->document());

    if (tab->document()->isModified()) {
        name = "• " + name;
    }

    tabBar->setTabText(index, name);
    tabBar->setTabToolTip(index, tab->document()->filePath().isEmpty() ? name : tab->document()->filePath());
    refreshFilesList();
}

void MainWindow::autoSaveCurrentDocumentOnFocusChange()
{
    auto *manager = currentDocumentManager();
    if (!manager || !manager->autoSaveEnabled()) {
        return;
    }

    auto *document = manager->document();
    if (!document->isNew() && !document->isReadOnly() && document->isModified()) {
        manager->save();
    }
}

void MainWindow::applyFocusView(FocusView view)
{
    cancelLiveResize();

    const bool showEditor = (view != FocusViewPreviewOnly);
    const bool showPreview = (view != FocusViewEditorOnly);

    bool previewWasHidden = false;
    if (previewStack) {
        previewWasHidden = !previewStack->isVisible();
    }

    if (editorStack) {
        editorStack->setVisible(showEditor);
    }
    if (previewStack) {
        previewStack->setVisible(showPreview);
    }

    // Keep legacy htmlPreviewVisible in sync so older code paths stay happy.
    appSettings->setHtmlPreviewVisible(showPreview);

    adjustEditor();

    if (showPreview && previewWasHidden) {
        for (DocumentTab *tab : tabs) {
            if (tab && tab->htmlPreview()) {
                tab->htmlPreview()->updatePreview();
            }
        }
    }
}

void MainWindow::syncFocusViewActions(FocusView view)
{
    QAction *split = appAction(AppActions::LayoutSplit);
    QAction *editorOnly = appAction(AppActions::LayoutEditorOnly);
    QAction *previewOnly = appAction(AppActions::LayoutPreviewOnly);

    if (split) split->setChecked(view == FocusViewSplit);
    if (editorOnly) editorOnly->setChecked(view == FocusViewEditorOnly);
    if (previewOnly) previewOnly->setChecked(view == FocusViewPreviewOnly);
}

void MainWindow::loadTheme()
{
    QString err;
    QString themeName = appSettings->themeName();
    ThemeRepository themeRepo(appSettings->themeDirectoryPath());

    theme = themeRepo.loadTheme(themeName, err);

    if (!theme.name().isEmpty()) {
        appSettings->setThemeName(theme.name());
    }

    const ColorScheme colorScheme = currentColorScheme();
    ChromeColors chromeColors(colorScheme);

    primaryIconTheme = new SvgIconTheme(":/icons");
    primaryIconTheme->setColor(QIcon::Normal, chromeColors.color(ChromeColors::SecondaryLabel, ChromeColors::NormalState));
    primaryIconTheme->setColor(QIcon::Active, chromeColors.color(ChromeColors::SecondaryLabel, ChromeColors::ActiveState));
    primaryIconTheme->setColor(QIcon::Selected, chromeColors.color(ChromeColors::SecondaryLabel, ChromeColors::PressedState));
    primaryIconTheme->setColor(QIcon::Disabled, chromeColors.color(ChromeColors::SecondaryLabel, ChromeColors::DisabledState));

    secondaryIconTheme = new SvgIconTheme(":/icons");
    secondaryIconTheme->setColor(QIcon::Normal, chromeColors.color(ChromeColors::SecondaryLabel, ChromeColors::NormalState));
    secondaryIconTheme->setColor(QIcon::Active, chromeColors.color(ChromeColors::SecondaryLabel, ChromeColors::NormalState));
    secondaryIconTheme->setColor(QIcon::Selected, chromeColors.color(ChromeColors::SecondaryLabel, ChromeColors::PressedState));
    secondaryIconTheme->setColor(QIcon::Disabled, chromeColors.color(ChromeColors::SecondaryLabel, ChromeColors::DisabledState));
}

void MainWindow::setupActions()
{
    // File Menu Actions

    m_actions->connect(AppActions::New, this, [this]() {
        addDocumentTab();
    });
    m_actions->connect(AppActions::Open, this, [this]() {
        QString startPath = currentDocument() ? currentDocument()->filePath() : QString();
        QFileInfo info(startPath);
        QString startDir = info.exists() ? info.absolutePath() : QString();

        QString filePath = QFileDialog::getOpenFileName(this, tr("Open File"), startDir,
            tr("Markdown files (*.md *.markdown *.mdown *.mkd *.mkdn *.txt);;All files (*)"));

        if (!filePath.isEmpty()) {
            openPath(filePath);
        }
    });

    m_actions->connect(AppActions::OpenWorkspace, this, &MainWindow::openWorkspaceFromFile);
    m_actions->connect(AppActions::SaveWorkspaceAs, this, &MainWindow::saveWorkspaceAs);

    auto reopenLastAction = appAction(AppActions::ReopenLastClosed);

#ifdef Q_OS_WIN32
    const BookmarkList recentFiles = Library().recentFiles();
#endif

    for (int i = AppActions::OpenMostRecent; i <= AppActions::OpenLeastRecent; i++) {
        int index = i - AppActions::OpenMostRecent;
        bool enableReopenLast = false;
        auto action = appAction((AppActions::ActionType)i);

#ifndef Q_OS_WIN32
        Library library;
        BookmarkList recentFiles = library.recentFiles();
#endif

        if (recentFiles.length() > index) {
            auto filePath = recentFiles.at(index).filePath();
            action->setText(filePath);
            action->setData(filePath);
            action->setVisible(true);
            enableReopenLast = true;
        } else {
            action->setVisible(false);
        }

        reopenLastAction->setEnabled(enableReopenLast);
        recentFilesActions.append(action);

        m_actions->connect((AppActions::ActionType)i, this, [this, action](bool checked) {
            Q_UNUSED(checked)

            if (action->data().isValid()) {
                openRecentFile(action->data().toString());
            }
        });
    }

    m_actions->connect(AppActions::ClearRecentFilesList, this, &MainWindow::clearRecentFileHistory);
    m_actions->connect(AppActions::Save, this, [this]() {
        if (auto *dm = currentDocumentManager()) {
            dm->saveFile();
            if (currentDocument() && !currentDocument()->isNew()) {
                maybeAddPathToWorkspace(currentDocument()->filePath());
            }
        }
    });
    m_actions->connect(AppActions::SaveAs, this, [this]() {
        if (auto *dm = currentDocumentManager()) {
            dm->saveAs();
            if (currentDocument() && !currentDocument()->isNew()) {
                maybeAddPathToWorkspace(currentDocument()->filePath());
            }
        }
    });
    m_actions->connect(AppActions::RenameFile, this, [this]() {
        if (auto *dm = currentDocumentManager()) {
            dm->rename();
            if (currentDocument() && !currentDocument()->isNew()) {
                maybeAddPathToWorkspace(currentDocument()->filePath());
            }
        }
    });
    m_actions->connect(AppActions::Reload, this, [this]() {
        if (auto *dm = currentDocumentManager()) dm->reload();
    });
    m_actions->connect(AppActions::Export, this, [this]() {
        if (auto *dm = currentDocumentManager()) dm->exportFile();
    });

    m_actions->connect(AppActions::CloseTab, this, [this]() {
        if (activeTabIndex >= 0) {
            closeTabAt(activeTabIndex);
        }
    });
    m_actions->connect(AppActions::NextTab, this, [this]() {
        if (tabs.size() < 2) return;
        int next = (activeTabIndex + 1) % tabs.size();
        tabBar->setCurrentIndex(next);
    });
    m_actions->connect(AppActions::PrevTab, this, [this]() {
        if (tabs.size() < 2) return;
        int prev = (activeTabIndex - 1 + tabs.size()) % tabs.size();
        tabBar->setCurrentIndex(prev);
    });

    m_actions->connect(AppActions::Quit, this, [this]() {
        close();
    });

    // Edit Menu Actions - delegated to current tab's editor via lambdas.

    auto editorAction = [this]<typename Ret, typename Cls>(Ret (Cls::*method)()) {
        return [this, method]() {
            if (auto *ed = currentEditor()) (ed->*method)();
        };
    };

    m_actions->connect(AppActions::Undo, this, editorAction(&MarkdownEditor::undo));
    m_actions->connect(AppActions::Redo, this, editorAction(&MarkdownEditor::redo));
    m_actions->connect(AppActions::Cut, this, editorAction(&MarkdownEditor::cut));
    m_actions->connect(AppActions::Copy, this, editorAction(&MarkdownEditor::copy));
    m_actions->connect(AppActions::Paste, this, editorAction(&MarkdownEditor::paste));
    m_actions->connect(AppActions::CopyHTML, this, &MainWindow::copyHtml);
    m_actions->connect(AppActions::SelectAll, this, editorAction(&MarkdownEditor::selectAll));
    m_actions->connect(AppActions::Deselect, this, editorAction(&MarkdownEditor::deselectText));
    m_actions->connect(AppActions::InsertImage, this, editorAction(&MarkdownEditor::insertImage));
    m_actions->connect(AppActions::Find, findReplace, &FindReplace::showFindView);
    m_actions->connect(AppActions::Replace, findReplace, &FindReplace::showReplaceView);
    m_actions->connect(AppActions::FindNext, findReplace, &FindReplace::findNext);
    m_actions->connect(AppActions::FindPrev, findReplace, &FindReplace::findPrevious);
    m_actions->connect(AppActions::Spelling, this, &MainWindow::runSpellCheck);

    // Format Menu Actions

    m_actions->connect(AppActions::Strong, this, editorAction(&MarkdownEditor::bold));
    m_actions->connect(AppActions::Emphasis, this, editorAction(&MarkdownEditor::italic));
    m_actions->connect(AppActions::Strikethrough, this, editorAction(&MarkdownEditor::strikethrough));
    m_actions->connect(AppActions::InsertHTMLComment, this, editorAction(&MarkdownEditor::insertComment));
    m_actions->connect(AppActions::IndentText, this, editorAction(&MarkdownEditor::indentText));
    m_actions->connect(AppActions::UnindentText, this, editorAction(&MarkdownEditor::unindentText));
    m_actions->connect(AppActions::CodeFences, this, editorAction(&MarkdownEditor::insertCodeFences));
    m_actions->connect(AppActions::BlockQuote, this, editorAction(&MarkdownEditor::createBlockquote));
    m_actions->connect(AppActions::StripBlockQuote, this, editorAction(&MarkdownEditor::removeBlockquote));
    m_actions->connect(AppActions::BulletListAsterisk, this, editorAction(&MarkdownEditor::createBulletListWithAsteriskMarker));
    m_actions->connect(AppActions::BulletListMinus, this, editorAction(&MarkdownEditor::createBulletListWithMinusMarker));
    m_actions->connect(AppActions::BulletListPlus, this, editorAction(&MarkdownEditor::createBulletListWithPlusMarker));
    m_actions->connect(AppActions::NumberedListPeriod, this, editorAction(&MarkdownEditor::createNumberedListWithPeriodMarker));
    m_actions->connect(AppActions::NumberedListParenthesis, this, editorAction(&MarkdownEditor::createNumberedListWithParenthesisMarker));
    m_actions->connect(AppActions::TaskList, this, editorAction(&MarkdownEditor::createTaskList));
    m_actions->connect(AppActions::TaskComplete, this, editorAction(&MarkdownEditor::toggleTaskComplete));

    // View Menu Actions

    appAction(AppActions::FullScreen)->setChecked(isFullScreen());
    m_actions->connect(AppActions::FullScreen, this, &MainWindow::toggleFullScreen);
    appAction(AppActions::DistractionFreeMode)->setChecked(false);
    m_actions->connect(AppActions::DistractionFreeMode, this, &MainWindow::toggleFocusMode);

    // Layout actions - exclusive group driving the focus view.
    layoutActionGroup = new QActionGroup(this);
    layoutActionGroup->setExclusive(true);
    layoutActionGroup->addAction(appAction(AppActions::LayoutSplit));
    layoutActionGroup->addAction(appAction(AppActions::LayoutEditorOnly));
    layoutActionGroup->addAction(appAction(AppActions::LayoutPreviewOnly));

    m_actions->connect(AppActions::LayoutSplit, this, [this]() {
        appSettings->setFocusView(FocusViewSplit);
    });
    m_actions->connect(AppActions::LayoutEditorOnly, this, [this]() {
        appSettings->setFocusView(FocusViewEditorOnly);
    });
    m_actions->connect(AppActions::LayoutPreviewOnly, this, [this]() {
        appSettings->setFocusView(FocusViewPreviewOnly);
    });

    m_actions->connect(AppActions::HemingwayMode, this, &MainWindow::toggleHemingwayMode);
    appAction(AppActions::DarkMode)->setChecked(appSettings->darkModeEnabled());
    m_actions->connect(AppActions::DarkMode, this, [this](bool enabled) {
        appSettings->setDarkModeEnabled(enabled);
        applyTheme();
    });
    appAction(AppActions::ShowSidebar)->setChecked(appSettings->sidebarVisible());
    m_actions->connect(AppActions::ShowSidebar, this, &MainWindow::toggleSidebarVisible);
    m_actions->connect(AppActions::ShowOutline, this, [this]() {
        sidebar->setVisible(true);
        sidebar->setCurrentTabIndex(OutlineSidebarTab);
    });
    m_actions->connect(AppActions::ShowSessionStatistics, this, [this]() {
        sidebar->setVisible(true);
        sidebar->setCurrentTabIndex(SessionStatsSidebarTab);
    });
    m_actions->connect(AppActions::ShowDocumentStatistics, this, [this]() {
        sidebar->setVisible(true);
        sidebar->setCurrentTabIndex(DocumentStatsSidebarTab);
    });
    m_actions->connect(AppActions::ShowCheatSheet, this, [this]() {
        sidebar->setVisible(true);
        sidebar->setCurrentTabIndex(CheatSheetSidebarTab);
    });
    m_actions->connect(AppActions::ZoomIn, this, editorAction(&MarkdownEditor::increaseFontSize));
    m_actions->connect(AppActions::ZoomOut, this, editorAction(&MarkdownEditor::decreaseFontSize));

    // Settings Menu Actions

    m_actions->connect(AppActions::ChangeTheme, this, &MainWindow::changeTheme);
    m_actions->connect(AppActions::ChangeFont, this, &MainWindow::changeFont);
    m_actions->connect(AppActions::SwitchApplicationLanguage, this, &MainWindow::onSetLocale);
    m_actions->connect(AppActions::PreviewOptions, this, &MainWindow::showPreviewOptions);
    m_actions->connect(AppActions::Preferences, this, &MainWindow::openPreferencesDialog);

    // Help Menu Actions

    m_helpMenu = new KHelpMenu(this);
    m_actions->connect(AppActions::AboutApp, m_helpMenu, &KHelpMenu::aboutApplication);
    m_actions->connect(AppActions::AboutKDE, m_helpMenu, &KHelpMenu::aboutKDE);
    m_actions->connect(AppActions::HelpContents, this, &MainWindow::showQuickReferenceGuide);
    m_actions->connect(AppActions::ReportBug, m_helpMenu, &KHelpMenu::reportBug);
    m_actions->connect(AppActions::Donate, m_helpMenu, &KHelpMenu::donate);
    m_actions->connect(AppActions::WhatsThis, this, &QWhatsThis::enterWhatsThisMode);
}

void MainWindow::setupGui()
{
    setObjectName("mainWindow");
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);

    findReplace = new FindReplace(nullptr, this);
    statusBarWidgets.append(findReplace);
    findReplace->setVisible(false);
    findReplace->setMatchCaseIcon(primaryIconTheme->icon("match-case"));
    findReplace->setWholeWordIcon(primaryIconTheme->icon("whole-word"));
    findReplace->setRegexSearchIcon(primaryIconTheme->icon("regex-search"));
    findReplace->setHighlightMatchesIcon(primaryIconTheme->icon("highlight-matches"));
    findReplace->setFindNextIcon(primaryIconTheme->icon("find-next"));
    findReplace->setFindPreviousIcon(primaryIconTheme->icon("find-previous"));
    findReplace->setCloseIcon(primaryIconTheme->icon("close"));

    setupSidebar();
    setupMenuBar();
    setupStatusBar();
    setupTabBar();

    editorStack = new QStackedWidget(this);
    previewStack = new QStackedWidget(this);
    editorStack->setMinimumWidth(0.1 * layoutScreenWidth());
    previewStack->setMinimumWidth(0.1 * layoutScreenWidth());
    editorStack->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    previewStack->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    editorEmptyPane = new QWidget(this);
    editorEmptyPane->setObjectName(QStringLiteral("emptyEditorPane"));
    previewEmptyPane = new QWidget(this);
    previewEmptyPane->setObjectName(QStringLiteral("emptyPreviewPane"));
    editorStack->addWidget(editorEmptyPane);
    previewStack->addWidget(previewEmptyPane);

    previewFreezePane = new QWidget(this);
    previewFreezePane->setObjectName(QStringLiteral("previewFreezePane"));
    previewFreezePane->setAttribute(Qt::WA_StyledBackground, true);
    previewStack->addWidget(previewFreezePane);

    splitter = new QSplitter(this);
    splitter->addWidget(sidebar);
    splitter->addWidget(editorStack);
    splitter->addWidget(previewStack);
    splitter->setChildrenCollapsible(false);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 2);
    splitter->setStretchFactor(2, 1);
    splitter->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    connect(splitter, &QSplitter::splitterMoved, splitter, [this](int, int) {
        adjustEditorLayout();
        const int editorW = editorStack ? editorStack->width() : -1;
        if (editorW != m_lastSplitterEditorWidth) {
            adjustEditorContent();
        }
    });

    // Wrap the splitter with a vertical container so the tab bar sits right
    // below the menu bar, sharing the same height as the menu bar row.
    QWidget *container = new QWidget(this);
    container->setObjectName("centralContainer");
    container->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    QWidget *tabBarContainer = new QWidget(container);
    tabBarContainer->setObjectName("tabBarContainer");
    tabBarContainer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    // Ensure QSS background-color actually paints on this plain QWidget.
    tabBarContainer->setAttribute(Qt::WA_StyledBackground, true);

    QHBoxLayout *tabRow = new QHBoxLayout(tabBarContainer);
    tabRow->setContentsMargins(0, 0, 0, 0);
    tabRow->setSpacing(0);
    tabRow->addWidget(tabBar, 0);
    tabRow->addWidget(newTabButton, 0, Qt::AlignVCenter);
    tabRow->addStretch(1);

    QVBoxLayout *vbox = new QVBoxLayout(container);
    vbox->setContentsMargins(0, 0, 0, 0);
    vbox->setSpacing(0);
    vbox->addWidget(tabBarContainer, 0);
    vbox->addWidget(splitter, 1);

    setCentralWidget(container);

    // Geometry / state restore must happen AFTER all dock widgets, toolbars,
    // and the central widget are in place, otherwise QMainWindow can't place
    // them correctly and leaves phantom gaps.
    QSettings windowSettings;

    if (windowSettings.contains(GW_MAIN_WINDOW_GEOMETRY_KEY)) {
        restoreGeometry(windowSettings.value(GW_MAIN_WINDOW_GEOMETRY_KEY).toByteArray());
        restoreState(windowSettings.value(GW_MAIN_WINDOW_STATE_KEY).toByteArray());
    } else {
        adjustSize();
    }

    QList<int> sizes;
    int sidebarWidth = width() * 0.2;
    int otherWidth = (width() - sidebarWidth) / 2;
    sizes.append(sidebarWidth);
    sizes.append(otherWidth);
    sizes.append(otherWidth);

    splitter->setSizes(sizes);

    if (windowSettings.contains(GW_SPLITTER_GEOMETRY_KEY)) {
        splitter->restoreState(windowSettings.value(GW_SPLITTER_GEOMETRY_KEY).toByteArray());
    }

    m_resizeSettleTimer = new QTimer(this);
    m_resizeSettleTimer->setSingleShot(true);
    m_resizeSettleTimer->setInterval(kResizeSettleDelayMs);
    connect(m_resizeSettleTimer, &QTimer::timeout, this, &MainWindow::onResizeSettled);

    // Tab seeding (session restore + CLI file + fallback untitled) is driven
    // by the MainWindow ctor after setupGui() returns.
}

void MainWindow::setupTabBar()
{
    tabBar = new DocumentTabBar(this);
    tabBar->setObjectName("documentTabBar");
    tabBar->setTabsClosable(true);
    tabBar->setMovable(true);
    tabBar->setExpanding(false);
    tabBar->setDocumentMode(true);
    tabBar->setUsesScrollButtons(true);
    tabBar->setElideMode(Qt::ElideRight);
    tabBar->setDrawBase(false);
    // Hug content width so the new-tab button sits right after the last tab,
    // but still allow shrinking when the row is narrower than the tabs need
    // (QTabBar then shows its scroll arrows).
    tabBar->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);

    newTabButton = new QToolButton(this);
    newTabButton->setObjectName("newTabButton");
    newTabButton->setAutoRaise(true);
    newTabButton->setFocusPolicy(Qt::NoFocus);
    newTabButton->setToolTip(tr("New Tab"));
    newTabButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
    newTabButton->setIcon(primaryIconTheme->icon(QStringLiteral("add-tab")));

    connect(newTabButton, &QToolButton::clicked, this, [this]() {
        addDocumentTab();
    });

    connect(qApp, &QApplication::focusChanged, this, [this](QWidget *old, QWidget *) {
        if (!old) {
            return;
        }

        auto *editor = currentEditor();
        auto *preview = currentHtmlPreview();
        if ((editor && (old == editor || editor->isAncestorOf(old)))
            || (preview && (old == preview || preview->isAncestorOf(old)))) {
            autoSaveCurrentDocumentOnFocusChange();
        }
    });

    connect(tabBar, &QTabBar::currentChanged, this, [this](int index) {
        if (index >= 0 && index < tabs.size()) {
            activateTab(index);
        }
    });

    connect(tabBar, &QTabBar::tabCloseRequested, this, [this](int index) {
        closeTabAt(index);
    });

    connect(tabBar, &QTabBar::tabMoved, this, [this](int from, int to) {
        if (from == to) return;
        if (from < 0 || from >= tabs.size() || to < 0 || to >= tabs.size()) return;

        DocumentTab *activeBeforeMove = (activeTabIndex >= 0 && activeTabIndex < tabs.size())
            ? tabs[activeTabIndex] : nullptr;

        auto *tab = tabs.takeAt(from);
        tabs.insert(to, tab);

        if (activeBeforeMove) {
            activeTabIndex = tabs.indexOf(activeBeforeMove);
        }
        refreshFilesList();
    });
}

void MainWindow::setupMenuBar()
{
    QMenu *menu;

    // File Menu

    menu = addMenuBarMenu(tr("&File"));
    menu->addAction(appAction(AppActions::New));
    menu->addAction(appAction(AppActions::Open));

    QAction *openRecentAction = appAction(AppActions::OpenRecent);
    QMenu *submenu = menu->addMenu(openRecentAction->icon(), openRecentAction->text());
    connect(submenu, &QMenu::aboutToShow, this, &MainWindow::onAboutToShowMenuBarMenu);
    connect(submenu, &QMenu::aboutToHide, this, &MainWindow::onAboutToHideMenuBarMenu);

    submenu->addAction(appAction(AppActions::ReopenLastClosed));
    submenu->addSeparator();

    for (int i = AppActions::OpenMostRecent; i <= AppActions::OpenLeastRecent; i++) {
        submenu->addAction(appAction((AppActions::ActionType)i));
    }

    submenu->addSeparator();
    submenu->addAction(appAction(AppActions::ClearRecentFilesList));

    menu->addSeparator();
    menu->addAction(appAction(AppActions::OpenWorkspace));
    menu->addAction(appAction(AppActions::SaveWorkspaceAs));
    menu->addSeparator();
    menu->addAction(appAction(AppActions::Save));
    menu->addAction(appAction(AppActions::SaveAs));
    menu->addAction(appAction(AppActions::RenameFile));
    menu->addAction(appAction(AppActions::Reload));
    menu->addSeparator();
    menu->addAction(appAction(AppActions::Export));
    menu->addSeparator();
    menu->addAction(appAction(AppActions::CloseTab));
    menu->addAction(appAction(AppActions::NextTab));
    menu->addAction(appAction(AppActions::PrevTab));
    menu->addSeparator();
    menu->addAction(appAction(AppActions::Quit));

    // Edit Menu

    menu = addMenuBarMenu(tr("&Edit"));
    menu->addAction(appAction(AppActions::Undo));
    menu->addAction(appAction(AppActions::Redo));
    menu->addSeparator();
    menu->addAction(appAction(AppActions::Cut));
    menu->addAction(appAction(AppActions::Copy));
    menu->addAction(appAction(AppActions::Paste));
    menu->addAction(appAction(AppActions::CopyHTML));
    menu->addSeparator();
    menu->addAction(appAction(AppActions::SelectAll));
    menu->addAction(appAction(AppActions::Deselect));
    menu->addSeparator();
    menu->addAction(appAction(AppActions::InsertImage));
    menu->addSeparator();
    menu->addAction(appAction(AppActions::Find));
    menu->addAction(appAction(AppActions::Replace));
    menu->addAction(appAction(AppActions::FindNext));
    menu->addAction(appAction(AppActions::FindPrev));
    menu->addSeparator();
    menu->addAction(appAction(AppActions::Spelling));

    // Format Menu

    menu = addMenuBarMenu("&Format");
    menu->addAction(appAction(AppActions::Strong));
    menu->addAction(appAction(AppActions::Emphasis));
    menu->addAction(appAction(AppActions::Strikethrough));
    menu->addAction(appAction(AppActions::InsertHTMLComment));
    menu->addSeparator();
    menu->addAction(appAction(AppActions::IndentText));
    menu->addAction(appAction(AppActions::UnindentText));
    menu->addSeparator();
    menu->addAction(appAction(AppActions::CodeFences));
    menu->addSeparator();
    menu->addAction(appAction(AppActions::BlockQuote));
    menu->addAction(appAction(AppActions::StripBlockQuote));
    menu->addSeparator();
    menu->addAction(appAction(AppActions::BulletListAsterisk));
    menu->addAction(appAction(AppActions::BulletListMinus));
    menu->addAction(appAction(AppActions::BulletListPlus));
    menu->addSeparator();
    menu->addAction(appAction(AppActions::NumberedListPeriod));
    menu->addAction(appAction(AppActions::NumberedListParenthesis));
    menu->addSeparator();
    menu->addAction(appAction(AppActions::TaskList));
    menu->addAction(appAction(AppActions::TaskComplete));

    // View Menu

    menu = addMenuBarMenu(tr("&View"));
    menu->addAction(appAction(AppActions::FullScreen));
    menu->addAction(appAction(AppActions::DistractionFreeMode));

    QMenu *layoutMenu = menu->addMenu(primaryIconTheme->icon(QStringLiteral("view-layout")), tr("Layout"));
    connect(layoutMenu, &QMenu::aboutToShow, this, &MainWindow::onAboutToShowMenuBarMenu);
    connect(layoutMenu, &QMenu::aboutToHide, this, &MainWindow::onAboutToHideMenuBarMenu);
    layoutMenu->addAction(appAction(AppActions::LayoutSplit));
    layoutMenu->addAction(appAction(AppActions::LayoutEditorOnly));
    layoutMenu->addAction(appAction(AppActions::LayoutPreviewOnly));

    menu->addAction(appAction(AppActions::HemingwayMode));
    menu->addAction(appAction(AppActions::DarkMode));
    menu->addSeparator();
    menu->addAction(appAction(AppActions::ShowSidebar));
    menu->addAction(appAction(AppActions::ShowOutline));
    menu->addAction(appAction(AppActions::ShowSessionStatistics));
    menu->addAction(appAction(AppActions::ShowDocumentStatistics));
    menu->addAction(appAction(AppActions::ShowCheatSheet));
    menu->addSeparator();
    menu->addAction(appAction(AppActions::ZoomIn));
    menu->addAction(appAction(AppActions::ZoomOut));

    // Settings Menu

    menu = addMenuBarMenu(tr("&Settings"));
    menu->addAction(appAction(AppActions::ChangeTheme));
    menu->addAction(appAction(AppActions::ChangeFont));
    menu->addAction(appAction(AppActions::SwitchApplicationLanguage));
    menu->addAction(appAction(AppActions::PreviewOptions));
    menu->addAction(appAction(AppActions::Preferences));

    // Help Menu

    menu = addMenuBarMenu(tr("&Help"));
    menu->addAction(appAction(AppActions::HelpContents));
    menu->addAction(appAction(AppActions::WhatsThis));
    menu->addSeparator();
    menu->addAction(appAction(AppActions::ReportBug));
    menu->addSeparator();
    menu->addAction(appAction(AppActions::Donate));
    menu->addSeparator();
    menu->addAction(appAction(AppActions::AboutApp));
    menu->addAction(appAction(AppActions::AboutKDE));

    if (appSettings->fileHistoryEnabled()) {
        refreshRecentFiles();
    }

    if (isFullScreen() && appSettings->hideMenuBarInFullScreenEnabled()) {
        menuBar()->hide();
    }
}

void MainWindow::setupStatusBar()
{
    QGridLayout *statusBarLayout = new QGridLayout();
    statusBarLayout->setSpacing(0);
    statusBarLayout->setContentsMargins(0, 0, 0, 0);

    statusBarLayout->addWidget(findReplace, 0, 0, 1, 3);

    QFrame *leftWidget = new QFrame(statusBar());
    leftWidget->setObjectName("leftStatusBarWidget");
    QFrame *midWidget = new QFrame(statusBar());
    midWidget->setObjectName("midStatusBarWidget");
    QFrame *rightWidget = new QFrame(statusBar());
    rightWidget->setObjectName("rightStatusBarWidget");

    QHBoxLayout *leftLayout = new QHBoxLayout(leftWidget);
    leftWidget->setLayout(leftLayout);
    leftLayout->setContentsMargins(0,0,0,0);
    QHBoxLayout *midLayout = new QHBoxLayout(midWidget);
    midWidget->setLayout(midLayout);
    midLayout->setContentsMargins(0,0,0,0);
    QHBoxLayout *rightLayout = new QHBoxLayout(rightWidget);
    rightWidget->setLayout(rightLayout);
    rightLayout->setContentsMargins(0,0,0,0);

    QToolButton *button = new QToolButton();
    button->setDefaultAction(appAction(AppActions::ShowSidebar));
    button->setIcon(primaryIconTheme->icon("show-sidebar"));
    button->setObjectName("showSidebarButton");
    button->setFocusPolicy(Qt::NoFocus);

    leftLayout->addWidget(button, 0, Qt::AlignLeft);
    statusBarWidgets.append(button);

    timeIndicator = new TimeLabel(this);
    leftLayout->addWidget(timeIndicator, 0, Qt::AlignLeft);
    leftWidget->setContentsMargins(0, 0, 0, 0);
    statusBarWidgets.append(timeIndicator);

    if (!isFullScreen() || appSettings->displayTimeInFullScreenEnabled()) {
        timeIndicator->hide();
    }

    statusBarLayout->addWidget(leftWidget, 1, 0, 1, 1, Qt::AlignLeft);

    statusIndicator = new QLabel();
    midLayout->addWidget(statusIndicator, 0, Qt::AlignCenter);
    statusIndicator->hide();

    // Full path of the active document; set in changeDocumentDisplayName().
    filePathIndicator = new QLabel();
    filePathIndicator->setTextInteractionFlags(Qt::TextSelectableByMouse);

    midLayout->addWidget(filePathIndicator, 0, Qt::AlignCenter);
    midWidget->setContentsMargins(0, 0, 0, 0);
    statusBarLayout->addWidget(midWidget, 1, 1, 1, 1, Qt::AlignCenter);
    statusBarWidgets.append(filePathIndicator);

    button = new QToolButton();
    button->setDefaultAction(appAction(AppActions::DarkMode));
    button->setIcon(secondaryIconTheme->icon("dark-mode"));
    button->setFocusPolicy(Qt::NoFocus);

    rightLayout->addWidget(button, 0, Qt::AlignRight);
    statusBarWidgets.append(button);

    button = new QToolButton();
    button->setDefaultAction(appAction(AppActions::LayoutEditorOnly));
    button->setIcon(secondaryIconTheme->icon(QStringLiteral("layout-editor-only")));
    button->setIconSize(QSize(16, 16));
    button->setFocusPolicy(Qt::NoFocus);
    rightLayout->addWidget(button, 0, Qt::AlignRight);
    statusBarWidgets.append(button);

    button = new QToolButton();
    button->setDefaultAction(appAction(AppActions::LayoutSplit));
    button->setIcon(secondaryIconTheme->icon(QStringLiteral("view-layout")));
    button->setIconSize(QSize(16, 16));
    button->setFocusPolicy(Qt::NoFocus);
    rightLayout->addWidget(button, 0, Qt::AlignRight);
    statusBarWidgets.append(button);

    button = new QToolButton();
    button->setDefaultAction(appAction(AppActions::LayoutPreviewOnly));
    button->setIcon(secondaryIconTheme->icon(QStringLiteral("layout-preview-only")));
    button->setIconSize(QSize(16, 16));
    button->setFocusPolicy(Qt::NoFocus);
    rightLayout->addWidget(button, 0, Qt::AlignRight);
    statusBarWidgets.append(button);

    button = new QToolButton();
    button->setDefaultAction(appAction(AppActions::HemingwayMode));
    button->setIcon(secondaryIconTheme->icon("hemingway-mode"));
    button->setFocusPolicy(Qt::NoFocus);
    rightLayout->addWidget(button, 0, Qt::AlignRight);
    statusBarWidgets.append(button);

    button = new QToolButton();
    button->setDefaultAction(appAction(AppActions::DistractionFreeMode));
    button->setIcon(secondaryIconTheme->icon("distraction-free-mode"));
    button->setFocusPolicy(Qt::NoFocus);
    rightLayout->addWidget(button, 0, Qt::AlignRight);
    statusBarWidgets.append(button);

    button = new QToolButton();
    button->setDefaultAction(appAction(AppActions::FullScreen));
    button->setIcon(secondaryIconTheme->icon("full-screen"));
    button->setFocusPolicy(Qt::NoFocus);
    button->setObjectName("fullscreenButton");
    rightLayout->addWidget(button, 0, Qt::AlignRight);
    statusBarWidgets.append(button);

    rightWidget->setContentsMargins(0, 0, 0, 0);
    statusBarLayout->addWidget(rightWidget, 1, 2, 1, 1, Qt::AlignRight);

    QWidget *container = new QWidget(this);
    container->setObjectName("statusBarWidgetContainer");
    container->setLayout(statusBarLayout);
    container->setContentsMargins(0, 0, 2, 0);
    container->setStyleSheet("#statusBarWidgetContainer { border: 0; margin: 0; padding: 0 }");

    statusBar()->addWidget(container, 1);
    statusBar()->setSizeGripEnabled(false);
}

void MainWindow::setupSidebar()
{
    cheatSheetWidget = new QListWidget(this);

    cheatSheetWidget->setSelectionMode(QAbstractItemView::NoSelection);
    cheatSheetWidget->setAlternatingRowColors(false);

    cheatSheetWidget->addItem(tr("# Heading 1"));
    cheatSheetWidget->addItem(tr("## Heading 2"));
    cheatSheetWidget->addItem(tr("### Heading 3"));
    cheatSheetWidget->addItem(tr("#### Heading 4"));
    cheatSheetWidget->addItem(tr("##### Heading 5"));
    cheatSheetWidget->addItem(tr("###### Heading 6"));
    cheatSheetWidget->addItem(tr("*Emphasis* _Emphasis_"));
    cheatSheetWidget->addItem(tr("**Strong** __Strong__"));
    cheatSheetWidget->addItem(tr("1. Numbered List"));
    cheatSheetWidget->addItem(tr("* Bullet List"));
    cheatSheetWidget->addItem(tr("+ Bullet List"));
    cheatSheetWidget->addItem(tr("- Bullet List"));
    cheatSheetWidget->addItem(tr("> Block Quote"));
    cheatSheetWidget->addItem(tr("`Code Span`"));
    cheatSheetWidget->addItem(tr("``` Code Block"));
    cheatSheetWidget->addItem(tr("[Link](http://url.com \"Title\")"));
    cheatSheetWidget->addItem(tr("[Reference Link][ID]"));
    cheatSheetWidget->addItem(tr("[ID]: http://url.com \"Reference Definition\""));
    cheatSheetWidget->addItem(tr("![Image](./image.jpg \"Title\")"));
    cheatSheetWidget->addItem(tr("--- *** ___ Horizontal Rule"));

    documentStatsWidget = new DocumentStatisticsWidget(this);
    documentStatsWidget->setSelectionMode(QAbstractItemView::NoSelection);
    documentStatsWidget->setAlternatingRowColors(false);

    sessionStatsWidget = new SessionStatisticsWidget(this);
    sessionStatsWidget->setSelectionMode(QAbstractItemView::NoSelection);
    sessionStatsWidget->setAlternatingRowColors(false);

    outlineWidget = new OutlineWidget(nullptr, this);
    outlineWidget->setAlternatingRowColors(false);

    sessionStats = new SessionStatistics(this);
    connect(sessionStats, &SessionStatistics::wordCountChanged, sessionStatsWidget, &SessionStatisticsWidget::setWordCount);
    connect(sessionStats, &SessionStatistics::pageCountChanged, sessionStatsWidget, &SessionStatisticsWidget::setPageCount);
    connect(sessionStats, &SessionStatistics::wordsPerMinuteChanged, sessionStatsWidget, &SessionStatisticsWidget::setWordsPerMinute);
    connect(sessionStats, &SessionStatistics::writingTimeChanged, sessionStatsWidget, &SessionStatisticsWidget::setWritingTime);
    connect(sessionStats, &SessionStatistics::idleTimePercentageChanged, sessionStatsWidget, &SessionStatisticsWidget::setIdleTime);

    sidebar = new Sidebar(this);
    sidebar->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    sidebar->setMinimumWidth(0.1 * layoutScreenAvailableWidth());
    sidebar->setMaximumWidth(0.5 * layoutScreenAvailableWidth());

    folderViewWidget = new FolderViewWidget(this);
    filesViewWidget = new FilesViewWidget(folderViewWidget,
                                          primaryIconTheme->icon("open-file"),
                                          primaryIconTheme->icon("open-recent"),
                                          this);
    sidebar->addTab(primaryIconTheme->icon("open-file"), filesViewWidget, tr("Files"));
    connect(filesViewWidget, &FilesViewWidget::listModeChanged, this, &MainWindow::refreshFilesList);
    connect(filesViewWidget, &FilesViewWidget::openEntrySelected, this, [this](int index) {
        if (index >= 0 && index < tabs.size()) {
            tabBar->setCurrentIndex(index);
        }
    });
    connect(filesViewWidget, &FilesViewWidget::recentFileSelected, this, &MainWindow::openRecentFile);

    workspaceViewWidget = new WorkspaceViewWidget(this);
    sidebar->addTab(primaryIconTheme->icon("documentation"), workspaceViewWidget, tr("Workspace"));

    sidebar->addTab(primaryIconTheme->icon("outline"), outlineWidget, tr("Outline"));
    sidebar->addTab(primaryIconTheme->icon("session-statistics"), sessionStatsWidget, tr("Session Statistics"));
    sidebar->addTab(primaryIconTheme->icon("document-statistics"), documentStatsWidget, tr("Document Statistics"));
    sidebar->addTab(primaryIconTheme->icon("cheat-sheet"), cheatSheetWidget, tr("Cheat Sheet"), "cheatSheetTab");

    int tabIndex = QSettings().value("sidebarCurrentTab", (int)FirstSidebarTab).toInt();

    if ((tabIndex < 0) || (tabIndex >= sidebar->tabCount())) {
        tabIndex = (int) FirstSidebarTab;
    }

    sidebar->setCurrentTabIndex(tabIndex);

    QPushButton *button = sidebar->addButton(primaryIconTheme->icon("settings"), tr("Settings"));
    connect(button, &QPushButton::clicked, button, [this, button]() {
        static QMenu *popupMenu = nullptr;

        if (nullptr == popupMenu) {
            popupMenu = new QMenu(button);
        }

        popupMenu->addAction(appAction(AppActions::ChangeTheme));
        popupMenu->addAction(appAction(AppActions::ChangeFont));
        popupMenu->addAction(appAction(AppActions::SwitchApplicationLanguage));
        popupMenu->addAction(appAction(AppActions::PreviewOptions));
        popupMenu->addAction(appAction(AppActions::Preferences));
        popupMenu->popup(button->mapToGlobal(QPoint(button->width() / 2, -(button->height() / 2) - 10)));
    });

    sidebar->setActivityBarLocation(appSettings->activityBarLocation());
    sidebar->setOverflowIcon(primaryIconTheme->icon(QStringLiteral("chevron-down")));
    connect(appSettings, &AppSettings::activityBarLocationChanged,
            sidebar, &Sidebar::setActivityBarLocation);

    // Do not call updateSidebarForWindowWidth here: width() is still the
    // default (~640) before geometry restore, which falsely treats a wide
    // restored window as "narrow" and sticks sidebarHiddenForResize.
    if (!sidebarHiddenForResize && !focusModeEnabled && appSettings->sidebarVisible()) {
        sidebar->setAutoHideEnabled(false);
        sidebar->setVisible(true);
    } else {
        sidebar->setAutoHideEnabled(true);
        sidebar->setVisible(false);
    }

    connect(sidebar, &Sidebar::visibilityChanged, this, &MainWindow::onSidebarVisibilityChanged);
}

void MainWindow::adjustEditor()
{
    adjustEditorLayout();
    adjustEditorContent();
}

void MainWindow::adjustEditorLayout()
{
    int width = this->width();
    int sidebarWidth = 0;

    if (sidebar && sidebar->isVisible()) {
        sidebarWidth = sidebar->width();
    }

    int newMax = QWIDGETSIZE_MAX;
    if (previewStack && previewStack->isVisible() && editorStack && editorStack->isVisible()) {
        newMax = (width - sidebarWidth) / 2;
    }

    if (previewStack && m_lastPreviewMaxWidth != newMax) {
        previewStack->setMaximumWidth(newMax);
        m_lastPreviewMaxWidth = newMax;
    }
}

void MainWindow::adjustEditorContent()
{
    if (editorStack) {
        m_lastSplitterEditorWidth = editorStack->width();
    }

    if (auto *ed = currentEditor()) {
        ed->setupPaperMargins();
        ed->centerCursor();
    }
}

void MainWindow::updateSidebarForWindowWidth(int width)
{
    if (!sidebar) {
        return;
    }

    const int threshold = layoutScreenWidth() / 2;
    const bool narrow = sidebarHiddenForResize
        ? width < threshold + kSidebarResizeHysteresisPx
        : width < threshold - kSidebarResizeHysteresisPx;

    if (narrow) {
        sidebar->setVisible(false);
        sidebar->setAutoHideEnabled(true);
        sidebarHiddenForResize = true;
        return;
    }

    sidebarHiddenForResize = false;

    if (!focusModeEnabled && appSettings->sidebarVisible()) {
        sidebar->setAutoHideEnabled(false);
        sidebar->setVisible(true);
        ensureSidebarSplitterSize(splitter, sidebar, width);
    } else {
        sidebar->setAutoHideEnabled(true);
        sidebar->setVisible(false);
    }
}

void MainWindow::setAllPreviewResizeSuspended(bool suspended, HtmlPreview *flushPreview)
{
    for (DocumentTab *tab : tabs) {
        HtmlPreview *preview = tab ? tab->htmlPreview() : nullptr;
        if (!preview) {
            continue;
        }
        if (suspended) {
            preview->setResizeUpdatesSuspended(true);
        } else {
            preview->setResizeUpdatesSuspended(false, preview == flushPreview);
        }
    }
}

void MainWindow::resetPreviewLiveResizeState(HtmlPreview *preview)
{
    if (!preview) {
        return;
    }

    if (m_activePreviewBeforeResize.data() == preview) {
        m_activePreviewBeforeResize = nullptr;
    }

    for (int i = m_hiddenPreviewsDuringResize.size() - 1; i >= 0; --i) {
        if (m_hiddenPreviewsDuringResize[i].data() == preview) {
            m_hiddenPreviewsDuringResize.removeAt(i);
        }
    }

    preview->setUpdatesEnabled(true);
    preview->setAttribute(Qt::WA_DontShowOnScreen, false);
    preview->setVisible(true);
    preview->setResizeUpdatesSuspended(false, true);
}

void MainWindow::cancelLiveResize()
{
    if (!m_liveResizeActive && m_hiddenPreviewsDuringResize.isEmpty()) {
        return;
    }

    if (m_resizeSettleTimer && m_resizeSettleTimer->isActive()) {
        m_resizeSettleTimer->stop();
    }

    finalizeResizeAfterSettle();
}

void MainWindow::showPreviewFreezePane()
{
    if (!previewStack || !previewFreezePane) {
        return;
    }

    previewStack->setCurrentWidget(previewFreezePane);
}

void MainWindow::beginLiveResizeIfNeeded()
{
    if (m_liveResizeActive || !isVisible()) {
        return;
    }

    if (!previewStack || !previewStack->isVisible()) {
        return;
    }

    m_liveResizeActive = true;
    HtmlPreview *active = currentHtmlPreview();
    m_activePreviewBeforeResize = active;
    m_hiddenPreviewsDuringResize.clear();

    setAllPreviewResizeSuspended(true);

    // Suspend paint on every preview; only hide the active one (background tabs
    // are already off-screen in the stack - hide/show on all N engines was costly).
    for (DocumentTab *tab : tabs) {
        HtmlPreview *preview = tab ? tab->htmlPreview() : nullptr;
        if (!preview || previewStack->indexOf(preview) < 0) {
            continue;
        }

        preview->setAttribute(Qt::WA_DontShowOnScreen, true);
        preview->setUpdatesEnabled(false);
        if (preview == active) {
            m_hiddenPreviewsDuringResize.append(QPointer<HtmlPreview>(preview));
            preview->hide();
        }
    }

    showPreviewFreezePane();
}

void MainWindow::scheduleResizeSettle()
{
    beginLiveResizeIfNeeded();
    // Hot path: preview max-width only; paper margins wait for settle.
    adjustEditorLayout();

    if (m_resizeSettleTimer) {
        m_resizeSettleTimer->start();
    }
}

void MainWindow::endLiveResize()
{
    HtmlPreview *activePreview = m_activePreviewBeforeResize.data();

    for (DocumentTab *tab : tabs) {
        HtmlPreview *preview = tab ? tab->htmlPreview() : nullptr;
        if (!preview) {
            continue;
        }
        preview->setAttribute(Qt::WA_DontShowOnScreen, false);
        preview->setUpdatesEnabled(true);
    }

    for (const QPointer<HtmlPreview> &previewPtr : std::as_const(m_hiddenPreviewsDuringResize)) {
        HtmlPreview *preview = previewPtr.data();
        if (preview) {
            preview->show();
        }
    }

    m_hiddenPreviewsDuringResize.clear();

    if (activePreview && previewStack && previewStack->indexOf(activePreview) >= 0) {
        previewStack->setCurrentWidget(activePreview);
    }

    if (m_liveResizeActive) {
        setAllPreviewResizeSuspended(false, activePreview);
    }

    m_activePreviewBeforeResize = nullptr;
    m_liveResizeActive = false;
}

void MainWindow::finalizeResizeAfterSettle()
{
    updateSidebarForWindowWidth(width());
    endLiveResize();
    adjustEditorLayout();
    adjustEditorContent();
}

void MainWindow::onResizeSettled()
{
    finalizeResizeAfterSettle();
}

void MainWindow::adjustTabBarHeight()
{
    if (!tabBar || !menuBar()) {
        return;
    }

    int h = menuBar()->sizeHint().height();
    if (h <= 0) {
        return;
    }

    tabBar->setFixedHeight(h);
    if (newTabButton) {
        newTabButton->setFixedHeight(h);
        newTabButton->setFixedWidth(h);
        const int iconPx = qMax(8, (h * 11) / 20);
        newTabButton->setIconSize(QSize(iconPx, iconPx));
    }
}

ColorScheme MainWindow::currentColorScheme() const
{
    return appSettings->darkModeEnabled() ? theme.darkColorScheme() : theme.lightColorScheme();
}

QString MainWindow::htmlPreviewStyleSheetForCurrentTheme() const
{
    ChromeColors chromeColors(currentColorScheme());
    StyleSheetBuilder styler(chromeColors,
#ifdef Q_OS_WIN32
                             nullptr,
#else
                             secondaryIconTheme,
#endif
                             (InterfaceStyleRounded == appSettings->interfaceStyle()),
                             appSettings->editorFont(),
                             appSettings->previewTextFont(),
                             appSettings->previewCodeFont(),
                             appSettings->editorWidth());

    return styler.htmlPreviewStyleSheet();
}

void MainWindow::applyHtmlPreviewStyleSheetToAllTabs(const QString &css)
{
    if (css.isNull()) {
        return;
    }

#ifdef Q_OS_WIN32
    const ColorScheme colors = currentColorScheme();
#endif
    for (auto *tab : tabs) {
        if (tab->htmlPreview()) {
#ifdef Q_OS_WIN32
            tab->htmlPreview()->prepareForDisplay(css, colors.background, colors.foreground);
#else
            tab->htmlPreview()->setStyleSheet(css);
#endif
        }
    }
}

void MainWindow::applyTheme()
{
    if (!theme.name().isNull() && !theme.name().isEmpty()) {
        appSettings->setThemeName(theme.name());
    }

    const ColorScheme colorScheme = currentColorScheme();
    ChromeColors chromeColors(colorScheme);

    primaryIconTheme->setColor(QIcon::Normal, chromeColors.color(ChromeColors::SecondaryLabel, ChromeColors::NormalState));
    primaryIconTheme->setColor(QIcon::Active, chromeColors.color(ChromeColors::Label, ChromeColors::NormalState));
    primaryIconTheme->setColor(QIcon::Selected, chromeColors.color(ChromeColors::Label, ChromeColors::NormalState));
    primaryIconTheme->setColor(QIcon::Disabled, chromeColors.color(ChromeColors::SecondaryLabel, ChromeColors::DisabledState));

    secondaryIconTheme->setColor(QIcon::Normal, chromeColors.color(ChromeColors::SecondaryLabel, ChromeColors::NormalState));
    secondaryIconTheme->setColor(QIcon::Active, chromeColors.color(ChromeColors::SecondaryLabel, ChromeColors::ActiveState));
    secondaryIconTheme->setColor(QIcon::Selected, chromeColors.color(ChromeColors::SecondaryLabel, ChromeColors::PressedState));
    secondaryIconTheme->setColor(QIcon::Disabled, chromeColors.color(ChromeColors::SecondaryLabel, ChromeColors::DisabledState));

    if (sidebar != nullptr) {
        sidebar->setOverflowIcon(primaryIconTheme->icon(QStringLiteral("chevron-down")));
    }

    StyleSheetBuilder styler(chromeColors,
                             secondaryIconTheme,
                             (InterfaceStyleRounded == appSettings->interfaceStyle()),
                             appSettings->editorFont(),
                             appSettings->previewTextFont(),
                             appSettings->previewCodeFont(),
                             appSettings->editorWidth());

    for (auto *tab : tabs) {
        tab->applyColorScheme(colorScheme);
        if (tab->spelling()) {
            tab->spelling()->setErrorColor(colorScheme.error);
        }
    }

    QString styleSheet = styler.widgetStyleSheet();

    if (styleSheet.isNull()) {
        qCritical() << "Invalid widget style sheet provided.";
    } else {
        qApp->style()->unpolish(qApp);
        qApp->style()->unpolish(this);
        qApp->setStyleSheet(styleSheet);
        qApp->style()->polish(qApp);
        qApp->style()->polish(this);
    }

#ifdef Q_OS_WIN32
    if (!tabs.isEmpty())
#endif
    {
        QString previewSheet = styler.htmlPreviewStyleSheet();

        if (previewSheet.isNull()) {
            qCritical() << "Invalid HTML preview style sheet provided.";
        } else {
            applyHtmlPreviewStyleSheetToAllTabs(previewSheet);
        }
    }

    adjustTabBarHeight();
    adjustEditor();

    applyDarkModeToWindowFrame(this, appSettings->darkModeEnabled());
}

void MainWindow::runSpellCheck()
{
    auto *editor = currentEditor();
    auto *tab = currentTab();

    if (!editor || !tab) {
        return;
    }

    SpellCheckDialog *dialog = new SpellCheckDialog(editor);
    connect(dialog, &SpellCheckDialog::finished, tab->spelling(), &SpellCheckDecorator::rehighlight);

    dialog->show();
}

} // namespace ghostwriterpp
