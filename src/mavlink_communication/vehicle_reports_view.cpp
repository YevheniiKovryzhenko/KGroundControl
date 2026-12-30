/****************************************************************************
 *
 *    Copyright (C) 2026  Yevhenii Kovryzhenko. All rights reserved.
 *
 *    This program is free software: you can redistribute it and/or modify
 *    it under the terms of the GNU Affero General Public License as published by
 *    the Free Software Foundation, either version 3 of the License, or
 *    (at your option) any later version.
 *
 *    This program is distributed in the hope that it will be useful,
 *    but WITHOUT ANY WARRANTY; without even the implied warranty of
 *    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *    GNU Affero General Public License Version 3 for more details.
 *
 *    You should have received a copy of the
 *    GNU Affero General Public License Version 3
 *    along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 *    1. Redistributions of source code must retain the above copyright
 *       notice, this list of conditions, and the following disclaimer.
 *    2. Redistributions in binary form must reproduce the above copyright
 *       notice, this list of conditions, and the following disclaimer in
 *       the documentation and/or other materials provided with the
 *       distribution.
 *    3. No ownership or credit shall be claimed by anyone not mentioned in
 *       the above copyright statement.
 *    4. Any redistribution or public use of this software, in whole or in part,
 *       whether standalone or as part of a different project, must remain
 *       under the terms of the GNU Affero General Public License Version 3,
 *       and all distributions in binary form must be accompanied by a copy of
 *       the source code, as stated in the GNU Affero General Public License.
 *
 ****************************************************************************/

#include "general/widget_helpers.h"
#include "mavlink_communication/vehicle_reports_view.h"
#include "hardware_io/joystick_manager.h"
#include <QDateTime>
#include <QScrollBar>
#include <QPushButton>
#include <QVBoxLayout>
#include <QHeaderView>
#include <QStyle>
#include <QSet>
#include <QEvent>
#include <algorithm>
#include <QStyledItemDelegate>
#include <QResizeEvent>
#include <QFrame>

namespace
{
class ReportTree : public QTreeWidget
{
public:
    using QTreeWidget::QTreeWidget;

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QTreeWidget::resizeEvent(event);
        scheduleDelayedItemsLayout();
    }
};
class ReportDelegate : public QStyledItemDelegate
{
public:
    explicit ReportDelegate(QTreeWidget *tree) : QStyledItemDelegate(tree), tree_(tree) {}
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        int depth = 1;
        for (auto parent = index.parent(); parent.isValid(); parent = parent.parent())
            ++depth;
        const int width = std::max(40, tree_->viewport()->width() - depth * tree_->indentation() - 36);
        const QFontMetrics metrics(option.font);
        const auto bounds = metrics.boundingRect(QRect(0, 0, width, 100000), Qt::TextWordWrap,
                                                 index.data(Qt::DisplayRole).toString());
        return QSize(width, std::max(24, bounds.height() + 8));
    }

private:
    QTreeWidget *tree_;
};
} // namespace

VehicleReportsView::VehicleReportsView(QWidget *parent) : QWidget(parent)
{
    setObjectName("vehicleReports");
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    group_ = new CollapsibleGroup(this);
    group_->setObjectName("vehicleReportsGroup");
    group_->setTitle("Vehicle Reports (0)");
    auto *content = new QVBoxLayout;
    auto *clear = new QPushButton("Clear report history", this);
    clear->setObjectName("vehicleReportsClear");
    clear->setToolTip(
        "Clear the shared vehicle report history in all inspector windows. MAVLink messages are kept.");
    content->addWidget(clear);
    history_ = new ReportTree(this);
    history_->setObjectName("vehicleReportsHistory");
    widget_helpers::PanelStyle::tree(history_, widget_helpers::PanelStyle::Tree::Embedded);
    history_->setHeaderHidden(true);
    history_->setColumnCount(1);
    history_->setItemDelegate(new ReportDelegate(history_));
    history_->setTextElideMode(Qt::ElideNone);
    history_->setWordWrap(true);
    history_->setUniformRowHeights(false);
    history_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    history_->header()->setSectionResizeMode(QHeaderView::Stretch);
    history_->setMinimumHeight(180);
    history_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    history_->setToolTip("Reports for the selected system/component. Expand a command response to see matching "
                         "reasons. Severity icons have descriptive tooltips.");
    content->addWidget(history_);
    group_->setContentLayout(content);
    content->parentWidget()->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    group_->setCollapsed(true);
    layout->addWidget(group_);
    auto resizeCollapsed = [this](bool collapsed) {
        group_->layout()->invalidate();
        group_->layout()->activate();
        if (collapsed)
            setFixedHeight(group_->sizeHint().height());
        else {
            setMinimumHeight(0);
            setMaximumHeight(QWIDGETSIZE_MAX);
        }
        updateGeometry();
    };
    resizeCollapsed(true);
    refreshTimer_.setSingleShot(true);
    refreshTimer_.setInterval(100);
    connect(&refreshTimer_, &QTimer::timeout, this, &VehicleReportsView::refresh);
    connect(clear, &QPushButton::clicked, this, [this]() {
        if (store_)
            store_->clear();
    });
    connect(group_, &CollapsibleGroup::collapsedChanged, this, [this, resizeCollapsed](bool collapsed) {
        resizeCollapsed(collapsed);
        refresh();
    });
}

void VehicleReportsView::setStore(VehicleReportStore *store)
{
    if (store_)
        disconnect(store_, nullptr, this, nullptr);
    store_ = store;
    if (store_) {
        connect(store_, &VehicleReportStore::changed, this, &VehicleReportsView::changed);
        connect(store_, &QObject::destroyed, this, [this]() {
            store_.clear();
            refresh();
        });
    }
    changed();
}

void VehicleReportsView::setTarget(int system, int component)
{
    if (system_ == system && component_ == component) {
        changed();
        return;
    }
    system_ = system;
    component_ = component;
    history_->clear();
    changed();
}

void VehicleReportsView::changed()
{
    if (!refreshTimer_.isActive())
        refreshTimer_.start();
}

void VehicleReportsView::refresh()
{
    if (auto *header = group_->findChild<QFrame *>("cgHeader")) {
        const auto palette = history_->palette();
        const QString css =
            QString("QFrame#cgHeader { background-color: %1; border-radius: 3px; padding: 1px; } QLabel, "
                    "QToolButton { color: %2; }")
                .arg(palette.color(QPalette::Button).name(), palette.color(QPalette::ButtonText).name());
        if (header->styleSheet() != css)
            header->setStyleSheet(css);
    }
    QVector<VehicleReport> reports;
    if (store_)
        for (const auto &r : store_->snapshot())
            if (r.system == system_ && r.component == component_)
                reports.append(r);
    auto *scroll = history_->verticalScrollBar();
    const bool follow = scroll->value() >= scroll->maximum() - 2;
    const int position = scroll->value();
    QSet<quint64> expanded;
    for (int i = 0; i < history_->topLevelItemCount(); ++i) {
        const auto *item = history_->topLevelItem(i);
        if (item->isExpanded())
            expanded.insert(item->data(0, Qt::UserRole).toULongLong());
    }
    history_->clear();
    // Deduplicate transport copies only, within the same endpoint and connection session.
    QVector<VehicleReport> unique;
    for (const auto &r : reports) {
        bool duplicate = false;
        for (auto it = unique.rbegin(); it != unique.rend(); ++it) {
            if (r.timestamp - it->timestamp > 1000)
                break;
            if (r.connection == it->connection && r.session == it->session &&
                r.text.simplified() == it->text.simplified() && r.category != it->category &&
                ((r.category == "Event" && it->category == "Vehicle") ||
                 (r.category == "Vehicle" && it->category == "Event"))) {
                it->severity = std::min(it->severity, r.severity);
                duplicate = true;
                break;
            }
        }
        if (!duplicate)
            unique.append(r);
    }
    QHash<quint64, QTreeWidgetItem *> commands;
    auto decorate = [this](QTreeWidgetItem *item, const VehicleReport &r) {
        const QString link = linkName_ ? linkName_(r.connection) : QString();
        item->setText(0, QString("%1  [%2]  %3")
                             .arg(QDateTime::fromMSecsSinceEpoch(r.timestamp).toString("yyyy-MM-dd HH:mm:ss.zzz"),
                                  link.isEmpty() ? QString("Link %1").arg(r.connection) : link, r.text.trimmed()));
        const bool dark = history_->palette().color(QPalette::Base).lightness() < 128;
        if (r.severity <= MAV_SEVERITY_ERROR)
            item->setForeground(0, QColor(dark ? "#ff8585" : "#aa1616"));
        else if (r.severity == MAV_SEVERITY_WARNING)
            item->setForeground(0, QColor(dark ? "#ffc66d" : "#875000"));
        item->setIcon(0, style()->standardIcon(r.severity <= MAV_SEVERITY_ERROR ? QStyle::SP_MessageBoxCritical
                                               : r.severity == MAV_SEVERITY_WARNING
                                                   ? QStyle::SP_MessageBoxWarning
                                                   : QStyle::SP_MessageBoxInformation));
        item->setToolTip(0, VehicleReportStore::severityName(r.severity) + " · " + r.category);
        item->setData(0, Qt::UserRole, QVariant::fromValue(r.id));
    };
    for (const auto &r : unique)
        if (r.command) {
            auto *item = new QTreeWidgetItem;
            decorate(item, r);
            commands.insert(r.id, item);
        }
    int count = 0;
    for (const auto &r : unique) {
        auto *item = r.command ? commands.value(r.id) : new QTreeWidgetItem;
        if (!r.command)
            decorate(item, r);
        QTreeWidgetItem *parent = nullptr;
        if (!r.command && r.severity <= MAV_SEVERITY_WARNING) {
            const QString text = r.text.toLower();
            const bool armReason = text.startsWith("arming denied") || text.startsWith("disarming denied");
            const bool modeReason = text.startsWith("mode change denied") || text.startsWith("flight mode denied");
            qint64 closest = 1001;
            for (const auto &ack : unique) {
                const qint64 delta = qAbs(r.timestamp - ack.timestamp);
                if (delta > 1000 || delta > closest || ack.connection != r.connection ||
                    ack.session != r.session || ack.commandResult == MAV_RESULT_ACCEPTED ||
                    ack.commandResult == MAV_RESULT_IN_PROGRESS)
                    continue;
                if ((armReason && ack.command == MAV_CMD_COMPONENT_ARM_DISARM) ||
                    (modeReason &&
                     (ack.command == MAV_CMD_DO_SET_MODE || ack.command == MAV_CMD_DO_SET_STANDARD_MODE))) {
                    parent = delta == closest ? nullptr : commands.value(ack.id);
                    closest = delta;
                }
            }
        }
        if (parent)
            parent->addChild(item);
        else {
            history_->addTopLevelItem(item);
            ++count;
        }
    }
    for (auto *item : commands)
        item->setExpanded(expanded.contains(item->data(0, Qt::UserRole).toULongLong()));
    group_->setTitle(QString("Vehicle Reports (%1)").arg(count));
    scroll->setValue(follow ? scroll->maximum() : position);
}

void VehicleReportsView::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange)
        changed();
}
