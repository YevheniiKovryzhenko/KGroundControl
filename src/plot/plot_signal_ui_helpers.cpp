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

#include "plot/plot_signal_ui_helpers.h"

#include <QSignalBlocker>

#include "plot/plot_signal_registry.h"

namespace plot_signal_ui_helpers {

static constexpr const char* kPlotBindingConnected = "_plotBindingConnected";

void populateSignalCombo(QComboBox* combo, const QVector<PlotSignalDef>& definitions)
{
    if (!combo) return;
    const QString selected = combo->currentData().toString();
    QSignalBlocker blocker(combo);
    combo->clear();
    for (const auto& signal : definitions) {
        combo->addItem(signal.displayLabel(), signal.id);
        combo->setItemData(combo->count() - 1, signal.id, Qt::ToolTipRole);
    }
    const int index = combo->findData(selected);
    if (!selected.isEmpty()) combo->setCurrentIndex(index);
    combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    combo->setMinimumContentsLength(25);
    combo->setMaxVisibleItems(20);
}

void bindPlotCheckBox(QCheckBox* cb, const QString& id, const QString& label)
{
    if (!cb) return;

    cb->setText(QString());
    cb->setProperty(kPlotIdProperty, id);
    cb->setProperty(kPlotLabelProperty, label);
    cb->setEnabled(!id.isEmpty());
    PlotSignalRegistry::instance().updateLabel(id, label);

    // Inspector rows are reused when the selected source changes. Read the
    // current ID on each toggle so a reused checkbox never tags its old field.
    if (!cb->property(kPlotBindingConnected).toBool()) {
        QObject::connect(cb, &QCheckBox::toggled, cb, [cb](bool on){
            const QString plotId = cb->property(kPlotIdProperty).toString();
            if (plotId.isEmpty()) return;
            const QString plotLabel = cb->property(kPlotLabelProperty).toString();
            PlotSignalRegistry::instance().setTagged(PlotSignalDef{ plotId, plotLabel }, on);
        });
        cb->setProperty(kPlotBindingConnected, true);
    }

    QSignalBlocker blocker(cb);
    cb->setChecked(PlotSignalRegistry::instance().isTagged(id));
}

QCheckBox* createPlotCheckBox(QWidget* parent, const QString& id, const QString& label)
{
    auto* cb = new QCheckBox(parent);
    bindPlotCheckBox(cb, id, label);
    return cb;
}

void syncPlotCheckBoxes(QWidget* root, const QSet<QString>& taggedIds)
{
    if (!root) return;

    const auto checkboxes = root->findChildren<QCheckBox*>();
    for (QCheckBox* cb : checkboxes) {
        if (!cb || !cb->property(kPlotIdProperty).isValid()) continue;
        const QString id = cb->property(kPlotIdProperty).toString();
        const bool shouldBeChecked = taggedIds.contains(id);
        if (cb->isChecked() != shouldBeChecked) {
            QSignalBlocker blocker(cb);
            cb->setChecked(shouldBeChecked);
        }
    }
}

void syncPlotCheckBoxes(QWidget* root)
{
    syncPlotCheckBoxes(root, PlotSignalRegistry::instance().taggedIds());
}

} // namespace plot_signal_ui_helpers
