/*
 * SPDX-FileCopyrightText: 2026 Foster Barnes
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef FILES_VIEW_WIDGET_H
#define FILES_VIEW_WIDGET_H

#include <QIcon>
#include <QList>
#include <QScopedPointer>
#include <QString>
#include <QWidget>

namespace ghostwriterpp
{
class FolderViewWidget;

/**
 * Sidebar "Files" pane: a Folder / Open + Recent mode toggle over either the
 * folder tree or a flat list of open tabs followed by recent files.
 * The chosen mode is remembered across launches.
 */
class FilesViewWidget : public QWidget
{
    Q_OBJECT

public:
    struct Entry {
        QString label;
        QString filePath; // empty for untitled tabs
        bool active = false;
    };

    FilesViewWidget(FolderViewWidget *folderView,
                    const QIcon &folderIcon,
                    const QIcon &listIcon,
                    QWidget *parent = nullptr);
    ~FilesViewWidget() override;

    bool isListMode() const;

    // Open entries are in tab order; their position is the tab index.
    void setEntries(const QList<Entry> &open, const QList<Entry> &recent);

signals:
    void listModeChanged(bool listMode);
    void openEntrySelected(int tabIndex);
    void recentFileSelected(const QString &filePath);

private:
    class Private;
    QScopedPointer<Private> d;
};
} // namespace ghostwriterpp

#endif // FILES_VIEW_WIDGET_H
