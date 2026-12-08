/*
 * SPDX-FileCopyrightText: 2026 Foster Barnes
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <QButtonGroup>
#include <QHBoxLayout>
#include <QListWidget>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include "filesviewwidget.h"
#include "folderviewwidget.h"

namespace ghostwriterpp
{

static const char *_MODE_KEY = "folderView/listMode";

enum EntryKind { OpenEntry, RecentEntry };
static constexpr int _KIND_ROLE = Qt::UserRole;
static constexpr int _VALUE_ROLE = Qt::UserRole + 1;

class FilesViewWidget::Private
{
public:
    QStackedWidget *stack = nullptr;
    QListWidget *list = nullptr;
    QToolButton *folderButton = nullptr;
    QToolButton *listButton = nullptr;
};

static QToolButton *createModeButton(const QIcon &icon, const QString &toolTip, QWidget *parent)
{
    auto *button = new QToolButton(parent);
    button->setObjectName(QStringLiteral("filesViewModeButton"));
    button->setCheckable(true);
    button->setAutoRaise(true);
    button->setFocusPolicy(Qt::NoFocus);
    button->setIcon(icon);
    button->setToolTip(toolTip);
    return button;
}

static void addSectionHeader(QListWidget *list, const QString &text)
{
    auto *item = new QListWidgetItem(text, list);
    item->setFlags(Qt::NoItemFlags);
}

FilesViewWidget::FilesViewWidget(FolderViewWidget *folderView,
                                 const QIcon &folderIcon,
                                 const QIcon &listIcon,
                                 QWidget *parent)
    : QWidget(parent),
      d(new Private)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(2);

    auto *row = new QHBoxLayout();
    row->setContentsMargins(4, 4, 4, 0);
    row->setSpacing(2);
    d->folderButton = createModeButton(folderIcon, tr("Folder"), this);
    d->listButton = createModeButton(listIcon, tr("Open and Recent Files"), this);
    row->addWidget(d->folderButton);
    row->addWidget(d->listButton);
    row->addStretch(1);
    root->addLayout(row);

    auto *group = new QButtonGroup(this);
    group->setExclusive(true);
    group->addButton(d->folderButton);
    group->addButton(d->listButton);

    d->list = new QListWidget(this);
    d->list->setAlternatingRowColors(false);
    d->list->setSelectionMode(QAbstractItemView::SingleSelection);

    d->stack = new QStackedWidget(this);
    d->stack->addWidget(folderView);
    d->stack->addWidget(d->list);
    root->addWidget(d->stack, 1);

    const bool listMode = QSettings().value(_MODE_KEY, false).toBool();
    (listMode ? d->listButton : d->folderButton)->setChecked(true);
    d->stack->setCurrentWidget(listMode ? static_cast<QWidget *>(d->list) : folderView);

    connect(d->listButton, &QToolButton::toggled, this, [this, folderView](bool checked) {
        d->stack->setCurrentWidget(checked ? static_cast<QWidget *>(d->list) : folderView);
        QSettings().setValue(_MODE_KEY, checked);
        emit listModeChanged(checked);
    });

    // Single click opens, matching the folder tree; Enter goes through itemActivated.
    auto onItem = [this](QListWidgetItem *item) {
        if (!item || !(item->flags() & Qt::ItemIsEnabled)) {
            return;
        }
        if (item->data(_KIND_ROLE).toInt() == OpenEntry) {
            emit openEntrySelected(item->data(_VALUE_ROLE).toInt());
        } else {
            emit recentFileSelected(item->data(_VALUE_ROLE).toString());
        }
    };
    connect(d->list, &QListWidget::itemClicked, this, onItem);
    connect(d->list, &QListWidget::itemActivated, this, onItem);
}

FilesViewWidget::~FilesViewWidget() = default;

bool FilesViewWidget::isListMode() const
{
    return d->listButton->isChecked();
}

void FilesViewWidget::setEntries(const QList<Entry> &open, const QList<Entry> &recent)
{
    const QSignalBlocker blocker(d->list);
    const int scroll = d->list->verticalScrollBar()->value();
    d->list->clear();

    addSectionHeader(d->list, tr("Open"));
    for (int i = 0; i < open.size(); ++i) {
        auto *item = new QListWidgetItem(open[i].label, d->list);
        item->setData(_KIND_ROLE, OpenEntry);
        item->setData(_VALUE_ROLE, i);
        item->setToolTip(open[i].filePath);
        if (open[i].active) {
            d->list->setCurrentItem(item);
        }
    }

    if (!recent.isEmpty()) {
        addSectionHeader(d->list, tr("Recent"));
    }
    for (const Entry &entry : recent) {
        auto *item = new QListWidgetItem(entry.label, d->list);
        item->setData(_KIND_ROLE, RecentEntry);
        item->setData(_VALUE_ROLE, entry.filePath);
        item->setToolTip(entry.filePath);
    }

    d->list->verticalScrollBar()->setValue(scroll);
}

} // namespace ghostwriterpp
