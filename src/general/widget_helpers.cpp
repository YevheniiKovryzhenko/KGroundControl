/****************************************************************************
 *
 *    Copyright (C) 2025-2026  Yevhenii Kovryzhenko. All rights reserved.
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

#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QStyle>
#include <iterator>

namespace {
// Use Qt's checkbox hit area and keyboard handling in both lists. Paint the
// mark explicitly so a selected row cannot wash it out with the highlight color.
class ConnectionRow final : public QStyledItemDelegate
{
public:
    explicit ConnectionRow(QListWidget *parent, bool showStatus)
        : QStyledItemDelegate(parent), showStatus_(showStatus)
    {
        parent->setMouseTracking(true);
        parent->setStyleSheet(
            "QListWidget::item { padding: 8px; background: palette(button); color: palette(button-text); }"
            "QListWidget::item:hover:!selected { background: palette(midlight); }"
            "QListWidget::item:selected { background: palette(highlight); color: palette(highlighted-text); }");
    }

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const override
    {
        return {1, option.fontMetrics.height() * (showStatus_ ? 2 : 1) + 18};
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QStyleOptionViewItem row(option);
        initStyleOption(&row, index);
        auto *style = row.widget->style();
        const auto area = style->subElementRect(QStyle::SE_ItemViewItemText, &row, row.widget).adjusted(3, 0, -3, 0);
        const auto indicator = style->subElementRect(QStyle::SE_ItemViewItemCheckIndicator, &row, row.widget);
        row.features.setFlag(QStyleOptionViewItem::HasCheckIndicator, false);
        const auto name = row.text;
        row.text.clear();
        style->drawControl(QStyle::CE_ItemViewItem, &row, painter, row.widget);

        painter->save();
        const bool selected = row.state & QStyle::State_Selected;
        const auto ink = row.palette.color(selected ? QPalette::HighlightedText : QPalette::ButtonText);
        const auto paper = row.palette.color(selected ? QPalette::Highlight : QPalette::Button);
        const bool checked = row.checkState == Qt::Checked;
        painter->setRenderHint(QPainter::Antialiasing);
        if (!(index.flags() & Qt::ItemIsUserCheckable)) painter->setOpacity(0.35);
        painter->setPen(ink);
        painter->setBrush(checked ? ink : paper);
        painter->drawRoundedRect(QRectF(indicator).adjusted(0.5, 0.5, -0.5, -0.5), 2, 2);
        if (checked) {
            painter->save();
            painter->translate(indicator.topLeft());
            painter->scale(indicator.width() / 14.0, indicator.height() / 14.0);
            painter->setPen(QPen(paper, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter->drawPolyline(QPolygonF{{3, 7}, {6, 10}, {11, 4}});
            painter->restore();
        }

        painter->setOpacity(1.0);
        const int line = row.fontMetrics.height();
        const int mid = area.center().y();
        const auto title = showStatus_ ? QRect(area.left(), mid - line, area.width(), line) : area;
        painter->drawText(title, Qt::AlignVCenter, row.fontMetrics.elidedText(name, Qt::ElideRight, area.width()));
        if (showStatus_) {
            auto state = index.data(Qt::UserRole + 2).toString();
            if (state.isEmpty()) state = checked ? tr("Open") : tr("Closed");
            const auto subtitle = index.data(Qt::UserRole + 1).toString() + " · " + state;
            painter->setOpacity(0.8);
            painter->drawText(QRect(area.left(), mid + 2, area.width(), line), Qt::AlignVCenter,
                              row.fontMetrics.elidedText(subtitle, Qt::ElideRight, area.width()));
        }
        painter->restore();
    }

private:
    const bool showStatus_;
};

// Display order is independent of the underlying QThread priority values.
struct PriorityOption {
    QThread::Priority value;
    const char *label;
};

constexpr PriorityOption priorities[] = {
    {QThread::HighestPriority, "Highest Priority"},
    {QThread::HighPriority, "High Priority"},
    {QThread::IdlePriority, "Idle Priority"},
    {QThread::InheritPriority, "Inherit Priority"},
    {QThread::LowPriority, "Low Priority"},
    {QThread::LowestPriority, "Lowest Priority"},
    {QThread::NormalPriority, "Normal Priority"},
    {QThread::TimeCriticalPriority, "Time Critical Priority"},
};
} // namespace

namespace widget_helpers {
namespace Priority {
const QStringList keys = [] {
    QStringList labels;
    for (const auto &option : priorities) labels.append(QString::fromLatin1(option.label));
    return labels;
}();

bool key2value(const QString &key, QThread::Priority &value)
{
    const auto row = keys.indexOf(key);
    if (row < 0) return false;
    value = priorities[row].value;
    return true;
}

QString value2key(QThread::Priority value)
{
    for (const auto &option : priorities)
        if (option.value == value) return QString::fromLatin1(option.label);
    return {};
}

int index(QThread::Priority value)
{
    for (int i = 0; i < std::ssize(priorities); ++i)
        if (priorities[i].value == value) return i;
    return 0;
}
} // namespace Priority

void installConnectionRows(QListWidget *list, bool showStatus)
{
    list->setItemDelegate(new ConnectionRow(list, showStatus));
}

void setCommandButtonActive(QPushButton *button, bool active)
{
    if (!button->property("telemetryStyleInitialized").toBool()) {
        button->setMinimumHeight(button->sizeHint().height());
        button->setProperty("telemetryStyleInitialized", true);
    }
    const QString color = button->window()->palette().color(QPalette::Window).lightness() > 128
        ? QStringLiteral("#a93232") : QStringLiteral("#e17878");
    const QString style = QStringLiteral("QPushButton[telemetryActive=\"true\"] { border: 2px solid %1; border-radius: 4px; font-weight: 600; background-color: palette(button); color: palette(button-text); }").arg(color);
    if (button->styleSheet() != style) button->setStyleSheet(style);
    if (button->property("telemetryActive").isValid() && button->property("telemetryActive").toBool() == active) return;
    button->setProperty("telemetryActive", active);
    button->style()->unpolish(button);
    button->style()->polish(button);
    button->update();
}

} // namespace widget_helpers
