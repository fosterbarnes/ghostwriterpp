/*
 * SPDX-FileCopyrightText: 2014-2026 Megan Conkle <megan.conkle@kdemail.net>
 * SPDX-FileCopyrightText: 2026 Nate Peterson
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MAIN_WINDOW_H
#define MAIN_WINDOW_H

#include <QAction>
#include <QEvent>
#include <QLabel>
#include <QList>
#include <QMainWindow>
#include <QHash>
#include <QMetaObject>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QSplitter>
#include <QStackedWidget>
#include <QStringList>
#include <QStringLiteral>
#include <QTabBar>
#include <QTimer>
#include <QToolButton>

#include <KActionCollection>
#include <KHelpMenu>
#include <KStandardAction>

#include "preview/htmlpreview.h"
#include "settings/appsettings.h"
#include "spelling/spellcheckdecorator.h"
#include "statistics/documentstatistics.h"
#include "statistics/documentstatisticswidget.h"
#include "statistics/sessionstatistics.h"
#include "statistics/sessionstatisticswidget.h"
#include "theme/svgicontheme.h"
#include "theme/theme.h"
#include "theme/themerepository.h"

#include "appactions.h"
#include "bookmark.h"
#include "documentmanager.h"
#include "documenttab.h"
#include "filesviewwidget.h"
#include "findreplace.h"
#include "folderviewwidget.h"
#include "outlinewidget.h"
#include "sidebar.h"
#include "timelabel.h"
#include "workspace.h"
#include "workspaceviewwidget.h"

class QShowEvent;

namespace ghostwriterpp
{
/**
 * Main window for the application.
 */
class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(const QString &filePath = QString(), QWidget *parent = nullptr);
    virtual ~MainWindow();

    // Open a path handed over from outside (macOS QFileOpenEvent or a second
    // launch forwarded over the single-instance socket). An empty path only
    // raises the window. Replaces a pristine Untitled seed tab.
    void openExternalPath(const QString &path);

protected:
    QSize sizeHint() const  override;
    void resizeEvent(QResizeEvent *event) override;
    void moveEvent(QMoveEvent *event) override;
    void keyPressEvent(QKeyEvent *e) override;
    bool eventFilter(QObject *obj, QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void changeEvent(QEvent *event) override;

private slots:
    void quitApplication();
    void changeTheme();
    void openPreferencesDialog();
    void toggleHemingwayMode(bool checked);
    void toggleFocusMode(bool checked);
    void toggleFullScreen(bool checked);
    void toggleHideMenuBarInFullScreen(bool checked);
    void toggleFileHistoryEnabled(bool checked);
    void toggleFolderViewShowAllFilesEnabled(bool checked);
    void toggleDisplayTimeInFullScreen(bool checked);
    void changeEditorWidth(EditorWidth editorWidth);
    void changeInterfaceStyle(InterfaceStyle style);
    void showQuickReferenceGuide();
    void changeFocusMode(FocusMode focusMode);
    void applyTheme();
    void refreshRecentFiles();
    void clearRecentFileHistory();
    void changeDocumentDisplayName(const QString &displayName);
    void onOperationStarted(const QString &description);
    void onOperationFinished();
    void changeFont();
    void onFontSizeChanged(int size);
    void onSetLocale();
    void copyHtml();
    void showPreviewOptions();
    void onAboutToHideMenuBarMenu();
    void onAboutToShowMenuBarMenu();
    void onSidebarVisibilityChanged(bool visible);
    void toggleSidebarVisible(bool visible);
    void runSpellCheck();
    void onResizeSettled();
    void openWorkspaceFromFile();
    void saveWorkspaceAs();

private:
    // Per-tab storage and chrome.
    QTabBar *tabBar;
    QStackedWidget *editorStack;
    QStackedWidget *previewStack;
    QWidget *editorEmptyPane = nullptr;
    QWidget *previewEmptyPane = nullptr;
    QWidget *previewFreezePane = nullptr;
    QList<DocumentTab *> tabs;
    int activeTabIndex;
    QToolButton *newTabButton;

    FindReplace* findReplace;
    QSplitter *splitter;
    Theme theme;
    Sidebar *sidebar;
    QLabel *filePathIndicator;
    QLabel *statusIndicator;
    TimeLabel *timeIndicator;
    FolderViewWidget *folderViewWidget = nullptr;
    FilesViewWidget *filesViewWidget = nullptr;
    WorkspaceViewWidget *workspaceViewWidget = nullptr;
    Workspace *workspace = nullptr;
    OutlineWidget *outlineWidget;
    DocumentStatisticsWidget *documentStatsWidget;
    SessionStatistics *sessionStats;
    SessionStatisticsWidget *sessionStatsWidget;
    QListWidget *cheatSheetWidget;
    bool menuBarMenuActivated;

    // macOS Finder/Dock opens (QFileOpenEvent) that arrive before the
    // constructor finishes are queued and opened once the window is shown.
    bool m_constructed = false;
    QStringList m_pendingExternalOpens;
    bool sidebarHiddenForResize;
    bool focusModeEnabled;
    bool hemingwayModeEnabled;
    SvgIconTheme *primaryIconTheme;
    SvgIconTheme *secondaryIconTheme;

    QList<QAction *> recentFilesActions;
    QList<QWidget *> statusBarWidgets;
    QList<QMetaObject::Connection> perTabConnections;
    QActionGroup *layoutActionGroup;

    AppSettings *appSettings;

    AppActions *m_actions;
    KActionCollection *m_actionCollection;

    KHelpMenu *m_helpMenu;

    QTimer *m_resizeSettleTimer = nullptr;
    bool m_liveResizeActive = false;
    int m_lastPreviewMaxWidth = -1;
    int m_lastSplitterEditorWidth = -1;
    QPointer<HtmlPreview> m_activePreviewBeforeResize;
    QList<QPointer<HtmlPreview>> m_hiddenPreviewsDuringResize;

    KActionCollection *actionCollection() const;

    QMenu *addMenuBarMenu(const QString &name);

    QAction *appAction(AppActions::ActionType actionType) const;

    // Per-tab accessors.
    DocumentTab *currentTab() const;
    MarkdownEditor *currentEditor() const;
    MarkdownDocument *currentDocument() const;
    DocumentManager *currentDocumentManager() const;
    HtmlPreview *currentHtmlPreview() const;
    DocumentStatistics *currentDocumentStats() const;

    // Tab management.
    DocumentTab *addDocumentTab(const Bookmark &location = Bookmark(), bool activate = true);
    void activateTab(int index);
    bool closeTabAt(int index);
    void wireActiveTab();
    void updateTabLabel(int index);
    void autoSaveCurrentDocumentOnFocusChange();
    void detachActiveTab(bool wasActive);
    void removeTabWidgets(DocumentTab *tab, int index);

    // Multi-tab session persistence.
    void persistOpenTabs();

    // Open a document or workspace file by path.
    void openPath(const QString &path);
    void openExternalFile(const QString &path);
    void openRecentFile(const QString &path);
    void refreshFilesList();

    // Workspace.
    bool openWorkspaceAtPath(const QString &path, bool replaceTabs);
    bool closeAllTabsForWorkspaceSwitch();
    void maybeAddPathToWorkspace(const QString &filePath);
    void addFilesToWorkspace();
    void removeSelectedWorkspaceMembers();
    QStringList currentSavedFilePaths() const;
    void refreshWorkspaceView();
    void updateWindowTitleForDocument(const QString &displayName);

    // Focus view.
    void applyFocusView(FocusView view);
    void syncFocusViewActions(FocusView view);

    void loadTheme();
    ColorScheme currentColorScheme() const;
    QString htmlPreviewStyleSheetForCurrentTheme() const;
    void applyHtmlPreviewStyleSheetToAllTabs(const QString &css);
    void setupActions();
    void setupGui();
    void setupMenuBar();
    void setupStatusBar();
    void setupSidebar();
    void setupTabBar();

    void adjustEditor();
    void adjustEditorLayout();
    void adjustEditorContent();
    void scheduleResizeSettle();
    void beginLiveResizeIfNeeded();
    void endLiveResize();
    void finalizeResizeAfterSettle();
    void cancelLiveResize();
    void resetPreviewLiveResizeState(HtmlPreview *preview);
    void updateSidebarForWindowWidth(int width);
    void showPreviewFreezePane();
    void setAllPreviewResizeSuspended(bool suspended, HtmlPreview *flushPreview = nullptr);
    void adjustTabBarHeight();
};
} // namespace ghostwriterpp

#endif
