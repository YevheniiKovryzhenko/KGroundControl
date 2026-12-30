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
#include "plot/plotting_manager.h"
#include "ui_plotting_manager.h"
#include "plot/plot_overlay.h"
#include <QResizeEvent>
#include <QTabBar>
#include "plot/plot_signal_registry.h"
#include "plot/plot_canvas.h"
#include "plot/plot_signal_ui_helpers.h"
#include <QColorDialog>
#include <QApplication>
#include <QMouseEvent>
#include <functional>
#include <QGroupBox>
#include <QLabel>
#include <QScrollBar>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QShortcut>
#include <QVBoxLayout>

// Axis limits accept scientific notation in both plot modes.
class SciDoubleSpinBox final : public QDoubleSpinBox {
public:
    using QDoubleSpinBox::QDoubleSpinBox;

    void setScientific(bool on)
    {
        if (scientific_ == on) return;
        scientific_ = on;
        const QSignalBlocker block(this);
        setValue(value());
        update();
    }

protected:
    QString textFromValue(double value) const override
    {
        if (scientific_) return QString::number(value, 'E', 3);
        auto text = QDoubleSpinBox::textFromValue(value);
        while (text.endsWith('0') && text.contains(locale().decimalPoint())) text.chop(1);
        if (text.endsWith(locale().decimalPoint())) text.chop(1);
        return text;
    }

    double valueFromText(const QString &text) const override
    {
        bool ok = false;
        const double value = text.toDouble(&ok);
        return ok ? value : QDoubleSpinBox::valueFromText(text);
    }

private:
    bool scientific_ = false;
};

namespace {
constexpr int BranchKey = Qt::UserRole + 1;

// A tree item uses a fixed height. Switch the row layout before measuring
// its panel so wrapped controls contribute their full height to the item.
class SettingRow final : public QWidget {
public:
    SettingRow(QWidget *parent, const QString &text, int labelWidth, QWidget *field)
        : QWidget(parent), layout_(new QBoxLayout(QBoxLayout::LeftToRight, this))
    {
        auto *label = new QLabel(text, this);
        label->setMinimumWidth(labelWidth);
        layout_->setContentsMargins(0, 0, 0, 0);
        layout_->setSpacing(8);
        layout_->addWidget(label);
        layout_->addWidget(field, 1);
        layout_->setSizeConstraint(QLayout::SetNoConstraint);
    }

    QSize minimumSizeHint() const override { return {0, layout_->minimumSize().height()}; }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        const auto required = layout_->itemAt(0)->minimumSize().width() + layout_->spacing()
                              + layout_->itemAt(1)->minimumSize().width();
        layout_->setDirection(event->size().width() < required ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    }

private:
    QBoxLayout *layout_;
};

// A tree caches row heights. Refresh the hint after nested layouts have
// processed visibility changes, including changes made while collapsed.
class SettingsPanel final : public QWidget {
public:
    SettingsPanel(QTreeWidget *tree, QTimer *relayout)
        : QWidget(tree), tree_(tree), relayout_(relayout)
    {
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setAutoFillBackground(true);
        setBackgroundRole(QPalette::Base);
    }

    QTreeWidgetItem *attach(QTreeWidgetItem *section)
    {
        layout()->setContentsMargins(8, 8, 8, 8);
        layout()->setSpacing(10);
        layout()->setAlignment(Qt::AlignTop);
        auto *item = new QTreeWidgetItem(section);
        item->setFirstColumnSpanned(true);
        tree_->setItemWidget(item, 0, this);
        index_ = tree_->indexFromItem(item);
        syncHeight();
        return item;
    }

protected:
    bool event(QEvent *event) override
    {
        const bool handled = QWidget::event(event);
        if (event->type() == QEvent::LayoutRequest || event->type() == QEvent::Show ||
            (event->type() == QEvent::Resize && hasHeightForWidth()))
            syncHeight();
        return handled;
    }

private:
    void syncHeight()
    {
        if (!index_.isValid()) return;
        const int height = hasHeightForWidth() ? heightForWidth(width()) : sizeHint().height();
        auto *item = tree_->itemFromIndex(index_);
        if (item->sizeHint(0).height() == height) return;

        setFixedHeight(height);
        item->setSizeHint(0, QSize(1, height));
        relayout_->start();
    }

    QTreeWidget *tree_;
    QTimer *relayout_;
    QPersistentModelIndex index_;
};

// Reordering stays within a branch so dragging cannot change a signal's source.
class SignalTree final : public QTreeWidget {
public:
    using QTreeWidget::QTreeWidget;
    std::function<void()> reordered;

protected:
    void mousePressEvent(QMouseEvent* event) override {
        QTreeWidget::mousePressEvent(event);
        start_ = event->position().toPoint();
        const auto index = indexAt(start_);
        dragging_ = event->button() == Qt::LeftButton && index.column() == 0 &&
                    index.data(Qt::UserRole).isValid();
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (!dragging_ || !(event->buttons() & Qt::LeftButton))
            return QTreeWidget::mouseMoveEvent(event);
        const auto pos = event->position().toPoint();
        if ((pos - start_).manhattanLength() < QApplication::startDragDistance()) return;
        auto* from = currentItem();
        auto* to = itemAt(pos);
        if (!from || !to || from == to || !from->isSelected() ||
            from->parent() != to->parent() || !to->data(0, Qt::UserRole).isValid()) return;

        auto* parent = from->parent() ? from->parent() : invisibleRootItem();
        const int old = parent->indexOfChild(from);
        const int target = parent->indexOfChild(to);
        const QSignalBlocker block(this);
        parent->insertChild(target, parent->takeChild(old));
        setCurrentItem(from);
        scrollToItem(from);
        reordered();
    }

private:
    QPoint start_;
    bool dragging_ = false;
};

QStringList signalPath(const PlotSignalDef& def) {
    auto path = def.id.split('/');
    const auto& label = def.label;
    if (path.first() == "mavlink" && path.size() >= 5) {
        const QString prefix = QString("MAVLink | %1/%2 ").arg(path[1], path[2]);
        const QString suffix = "." + path.last();
        QString message = path[3];
        if (label.startsWith(prefix) && label.endsWith(suffix))
            message = label.mid(prefix.size(), label.size() - prefix.size() - suffix.size());
        path[0] = "MAVLink";
        path[1].prepend("System ");
        path[2].prepend("Component ");
        if (path.size() >= 7 && path[4] == "array") {
            path[3] = "DEBUG_FLOAT_ARRAY";
            path[4] = "Arrays";
            path[5] = message.contains('[') ? message.section('[', 1).chopped(1) : path[5];
        } else {
            path[3] = message;
        }
    } else if (path.first() == "mocap" && path.size() >= 3) {
        const QString prefix = "Mocap | " + path[1] + " ";
        path[0] = "Mocap";
        path[1].prepend("Frame ");
        static const QHash<QString, QString> sections = {
            {"pos", "Position"}, {"quat", "Quaternion"}, {"euler", "Euler angles"},
            {"common", "Common"}, {"queue", "Queue depth"}
        };
        for (int i = 2; i < path.size() - 1; ++i) path[i] = sections.value(path[i], path[i]);
        if (label.startsWith(prefix)) path.last() = label.mid(prefix.size());
    } else if (path.first() == "remote_control" && path.size() == 3) {
        const QString prefix = "Remote Control | ";
        const QString suffix = "." + path.last();
        path[0] = "Remote Control";
        if (label.startsWith(prefix) && label.endsWith(suffix))
            path[1] = label.mid(prefix.size(), label.size() - prefix.size() - suffix.size());
    } else if (!label.isEmpty()) {
        path.last() = label;
    }
    return path;
}

QTreeWidgetItem* signalParent(QTreeWidgetItem* parent, QHash<QString, QTreeWidgetItem*>& branches,
                              const QString& id, const QStringList& titles, int group = -1) {
    int slash = -1;
    for (int i = 0; i + 1 < titles.size(); ++i) {
        slash = id.indexOf('/', slash + 1);
        const auto key = id.left(slash + 1);
        auto*& branch = branches[key];
        if (!branch) {
            branch = new QTreeWidgetItem(parent);
            branch->setData(0, BranchKey, key);
            if (group >= 0) branch->setData(0, Qt::UserRole, group);
            branch->setFlags(Qt::ItemIsEnabled);
            branch->setExpanded(true);
        }
        branch->setText(0, titles[i]);
        parent = branch;
    }
    return parent;
}
}

// Constructor / Destructor
PlottingManager::PlottingManager(QWidget* parent)
    : QWidget(parent)
    , ui(new Ui::PlottingManager)
{
    ui->setupUi(this);

    using widget_helpers::PanelStyle;
    PanelStyle::tabs(ui->modeTabs);
    ui->modeTabs->addTab(tr("2D Plot"));
    ui->modeTabs->addTab(tr("3D Plot"));
    ui->browserLayout->setContentsMargins(0, 0, 0, 0);
    ui->settingsLayout->setContentsMargins(0, 0, 0, 0);
    ui->splitter->setCollapsible(0, true);
    ui->splitter->setCollapsible(1, false);
    ui->splitter->setHandleWidth(6);
    ui->splitterLeft->setChildrenCollapsible(false);
    ui->splitterLeft->setMinimumWidth(fontMetrics().horizontalAdvance("Max Plot Rate (Hz):") + 180);
    ui->splitter->setStretchFactor(1, 1);
    ui->splitter->setSizes({0, 800});
    ui->splitterLeft->setSizes({320, 330});
    overlay_ = new PlotOverlay(ui->plotCanvas);
    // Collapse by splitter size so its handle remains draggable at the edge.
    connect(ui->splitter, &QSplitter::splitterMoved, this, [this] {
        const int width = ui->splitter->sizes().first();
        if (width > 0) sidebarWidth_ = width;
    });
    connect(overlay_, &PlotOverlay::toggleSidebar, this, [this] {
        const auto sizes = ui->splitter->sizes();
        const int total = sizes.first() + sizes.last();
        const int width = sizes.first() ? 0 : qMin(sidebarWidth_, total - ui->plotCanvas->minimumWidth());
        ui->splitter->setSizes({width, total - width});
    });
    auto *statusTimer = new QTimer(this);
    statusTimer->setSingleShot(true);
    connect(statusTimer, &QTimer::timeout, this, [this] {
        ui->status->clear();
        ui->status->setToolTip({});
    });
    connect(overlay_, &PlotOverlay::statusChanged, this, [this, statusTimer](const QString &message) {
        ui->status->setText(ui->status->fontMetrics().elidedText(message, Qt::ElideMiddle, ui->status->width()));
        ui->status->setToolTip(message);
        statusTimer->start(7000);
    });
    connect(overlay_, &PlotOverlay::pauseChanged, ui->plotCanvas, &PlotCanvas::setPaused);

    // All plot windows share acquisition but keep independent view state.
    registry_ = &PlotSignalRegistry::instance();
    ui->plotCanvas->setRegistry(registry_);

    // Refresh signals list when registry tags change (mocap/mavlink inspectors tag signals)
    connect(registry_, &PlotSignalRegistry::signalsChanged, this, &PlottingManager::refreshSignalList);

    // Build dynamic UI pieces and wire up behavior
    buildSettingsTree();
    setup3DGroupsTree();
    refreshSignalList();

    connectSignals();
    PanelStyle::tree(signalTree_, PanelStyle::Tree::Browser);
    PanelStyle::tree(ui->tree3DGroups, PanelStyle::Tree::Browser);
    PanelStyle::tree(ui->treeSettings, PanelStyle::Tree::Embedded);
    connect(ui->signalSearch, &QLineEdit::textChanged, this, &PlottingManager::filterBrowser);
    connect(ui->groupSearch, &QLineEdit::textChanged, this, &PlottingManager::filterBrowser);
    connect(ui->modeTabs, &QTabBar::currentChanged, this, &PlottingManager::onPlotModeChanged);
    onPlotModeChanged(ui->modeTabs->currentIndex());
}

void PlottingManager::filterBrowser()
{
    const bool groups = ui->modeTabs->currentIndex() == 1;
    auto *tree = groups ? ui->tree3DGroups : signalTree_;
    const auto query = (groups ? ui->groupSearch : ui->signalSearch)->text().trimmed();
    // Filtering only affects navigation. Hidden series keep plotting in order.
    const auto matches = [&](auto &self, QTreeWidgetItem *item, bool parentMatch) -> bool {
        const bool match = parentMatch || item->text(0).contains(query, Qt::CaseInsensitive)
                           || item->toolTip(0).contains(query, Qt::CaseInsensitive);
        bool visible = match;
        for (int i = 0; i < item->childCount(); ++i)
            visible |= self(self, item->child(i), match);
        item->setHidden(!visible);
        if (visible && !match) item->setExpanded(true);
        return visible;
    };
    for (int i = 0; i < tree->topLevelItemCount(); ++i)
        matches(matches, tree->topLevelItem(i), false);
}

void PlottingManager::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    updateRefresh();
}

void PlottingManager::hideEvent(QHideEvent *event)
{
    forceTimer_.stop();
    QWidget::hideEvent(event);
}

void PlottingManager::updateRefresh()
{
    const int hz = spinMaxRate->value();
    const bool periodic = chkForceUpdate->isChecked();
    ui->plotCanvas->setMaxPlotRateHz(hz);
    ui->plotCanvas->setDataDrivenRepaintEnabled(!periodic);
    if (periodic && isVisible() && !ui->plotCanvas->isPaused())
        forceTimer_.start(qMax(1, qRound(1000.0 / hz)));
    else
        forceTimer_.stop();
}

PlottingManager::~PlottingManager()
{
    delete ui;
}

void PlottingManager::setup3DGroupsTree() {
    auto* tree = ui->tree3DGroups;
    tree->setIndentation(14);
    tree->header()->setStretchLastSection(false);
    tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    tree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);

    tree->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    connect(tree, &QTreeWidget::itemChanged, this, [this, tree](QTreeWidgetItem *item, int column) {
        if (!item || item->parent()) return;
        const int index = tree->indexOfTopLevelItem(item);
        if (index < 0 || index >= groups3D_.size()) return;
        auto &group = groups3D_[index];
        if (column == 1) {
            group.enabled = item->checkState(1) == Qt::Checked;
            ui->plotCanvas->setGroups3D(groups3D_);
        } else if (column == 0) {
            const QSignalBlocker block(tree);
            const auto name = item->text(0).trimmed();
            for (const auto &other : std::as_const(groups3D_)) {
                if (name.isEmpty() || other.name == name) {
                    item->setText(0, group.name);
                    return;
                }
            }
            const bool follow = cameraTarget_->currentData() == group.name;
            group.name = name;
            item->setText(0, name);
            ui->plotCanvas->setGroups3D(groups3D_);
            if (follow) cameraTarget_->setCurrentIndex(cameraTarget_->findData(name));
            filterBrowser();
        }
    });

    connect(tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        const int idx = item ? item->data(0, Qt::UserRole).toInt() : -1;
        selectedGroupIndex_ = idx >= 0 && idx < groups3D_.size() ? idx : -1;
        const bool hidden = selectedGroupIndex_ < 0 || ui->modeTabs->currentIndex() != 1;
        groupSignalsSection->setHidden(hidden);
        groupStyleSection->setHidden(hidden);
        if (selectedGroupIndex_ < 0) return;

        loadGroupSignals(registry_->listSignals());

        // Loading a style must not trigger edits that replace the shared group list.
        const Plot3DGroup g = groups3D_.at(idx);
        const QSignalBlocker headStyle(cmbHeadPointStyle), headSize(spinHeadPointSize);
        const QSignalBlocker tailEnabled(chkTailEnable), tailTime(editTailTimeSpan);
        const QSignalBlocker pointStyle(cmbTailPointStyle), pointSize(spinTailPointSize);
        const QSignalBlocker lineStyle(cmbTailLineStyle), lineWidth(spinTailLineWidth);
        const QSignalBlocker dashLength(spinTailDashLength), gapLength(spinTailGapLength);

        auto showColor = [](QWidget* dot, const QColor& color) {
            if (dot) dot->setStyleSheet(QString("border-radius:8px; border:1px solid palette(dark); background:%1;").arg(color.name()));
        };
        showColor(headColorDot, g.headColor);
        showColor(tailColorDot, g.tailPointColor);
        showColor(tailLineColorDot, g.tailLineColor);
        cmbHeadPointStyle->setCurrentText(g.headPointStyle);
        spinHeadPointSize->setValue(g.headPointSize);
        chkTailEnable->setChecked(g.tailEnabled);
        editTailTimeSpan->setValue(g.tailTimeSpanSec);
        cmbTailPointStyle->setCurrentText(g.tailPointStyle);
        spinTailPointSize->setValue(g.tailPointSize);
        cmbTailLineStyle->setCurrentText(g.tailLineStyle);
        spinTailLineWidth->setValue(g.tailLineWidth);
        spinTailDashLength->setValue(g.tailDashLength);
        spinTailGapLength->setValue(g.tailGapLength);

        updateGroupStyleRows();
    });

    connect(ui->btnAddGroup, &QToolButton::clicked, this, [this, tree] {
        Plot3DGroup group;
        QSet<QString> names;
        for (const auto &existing : std::as_const(groups3D_)) names.insert(existing.name);
        int number = 1;
        do group.name = tr("Group %1").arg(number++); while (names.contains(group.name));
        group.color = QColor::fromHsv((groups3D_.size() * 60) % 360, 200, 200);
        const auto definitions = registry_->listSignals();
        for (int i = 0; i < 3; ++i) group.signalIds.append(definitions.value(i).id);
        groups3D_.append(group);
        ui->groupSearch->clear();
        updateGroups3DList();
        ui->plotCanvas->setGroups3D(groups3D_);
        tree->setCurrentItem(tree->topLevelItem(groups3D_.size() - 1));
        groupSignalsSection->setExpanded(true);
        ui->treeSettings->scrollToItem(groupSignalsSection, QAbstractItemView::PositionAtTop);
    });
}

void PlottingManager::loadGroupSignals(const QVector<PlotSignalDef> &definitions)
{
    if (selectedGroupIndex_ < 0) return;
    const auto &group = groups3D_.at(selectedGroupIndex_);
    attitudeMode_->setCurrentText(group.attitudeMode);
    const QStringList ids = {group.signalIds.value(0), group.signalIds.value(1), group.signalIds.value(2),
                             group.rollSignal, group.pitchSignal, group.yawSignal,
                             group.qxSignal, group.qySignal, group.qzSignal, group.qwSignal};
    bool missing = false;
    for (int i = 0; i < signalFields_.size(); ++i) {
        auto *field = signalFields_[i];
        const bool active = i < 3 || group.attitudeMode == (i < 6 ? "Euler" : "Quaternion");
        field->parentWidget()->setVisible(active);
        if (!active) continue;
        plot_signal_ui_helpers::populateSignalCombo(field, definitions);
        field->setMinimumContentsLength(12);
        int index = field->findData(ids[i]);
        if (index < 0 && !ids[i].isEmpty()) {
            missing = true;
            field->addItem(tr("Removed · %1").arg(ids[i]), ids[i]);
            index = field->count() - 1;
        }
        field->setCurrentIndex(index);
        field->setToolTip(field->currentText());
    }
    bindingError_->setText(missing ? tr("A signal was removed. Select a replacement or tag it again.")
                                   : tr("Select a different signal for each axis."));
    bindingError_->setVisible(missing || !group.hasDistinctSignals());
}

void PlottingManager::editGroupSignals()
{
    if (selectedGroupIndex_ < 0) return;
    auto &group = groups3D_[selectedGroupIndex_];
    const auto id = [this](int i) { return signalFields_[i]->currentData().toString(); };
    group.signalIds = {id(0), id(1), id(2)};
    if (group.attitudeMode == "Euler") {
        group.rollSignal = id(3);
        group.pitchSignal = id(4);
        group.yawSignal = id(5);
    } else if (group.attitudeMode == "Quaternion") {
        group.qxSignal = id(6);
        group.qySignal = id(7);
        group.qzSignal = id(8);
        group.qwSignal = id(9);
    }
    if (group.attitudeMode == "None" && attitudeMode_->currentText() != "None")
        cmbHeadPointStyle->setCurrentText("Axes");
    group.attitudeMode = attitudeMode_->currentText();

    // A reassigned axis may now belong under a different source branch.
    auto *root = ui->tree3DGroups->topLevelItem(selectedGroupIndex_);
    qDeleteAll(root->takeChildren());
    const auto definitions = registry_->listSignals();
    refreshGroupBindings(definitions);
    loadGroupSignals(definitions);
    filterBrowser();
    ui->plotCanvas->setGroups3D(groups3D_);
}

void PlottingManager::connectSignals() {
    connect(ui->plotCanvas, &PlotCanvas::editAxisTitle, this, &PlottingManager::editAxisTitle);
    // Time controls belong to the 2D view.
    connect(doubleTimeSpan, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &PlottingManager::apply2DAxisSettings);
    connect(cmbTimeUnits,   &QComboBox::currentTextChanged,                  this, &PlottingManager::apply2DAxisSettings);

    forceTimer_.setTimerType(Qt::PreciseTimer);
    connect(&forceTimer_, &QTimer::timeout, ui->plotCanvas, qOverload<>(&QWidget::update));
    connect(spinMaxRate, &QSpinBox::valueChanged, this, &PlottingManager::updateRefresh);
    connect(chkForceUpdate, &QCheckBox::toggled, this, &PlottingManager::updateRefresh);
    connect(overlay_, &PlotOverlay::pauseChanged, this, &PlottingManager::updateRefresh);

    // Bind each axis once. Automatic limits flow back without triggering edits.
    auto bindAxis = [this](int mode, AxisSettings &axis, QComboBox *scale, QCheckBox *expand,
                           QCheckBox *shrink, SciDoubleSpinBox *low, SciDoubleSpinBox *high, auto rangeSignal) {
        auto edit = [this, &axis, scale, expand, shrink, low, high, mode] {
            axis.autoExpand = expand->isChecked();
            axis.autoShrink = shrink->isChecked();
            axis.logScale = scale->currentIndex() == 1;
            const bool manual = !axis.autoExpand && !axis.autoShrink;
            low->setEnabled(manual);
            high->setEnabled(manual);
            if (manual) {
                axis.minVal = low->value();
                axis.maxVal = high->value();
            }
            if (mode == ui->modeTabs->currentIndex()) applyAxes();
        };
        connect(scale, &QComboBox::currentIndexChanged, this, edit);
        for (auto *box : {expand, shrink}) connect(box, &QCheckBox::toggled, this, edit);
        for (auto *box : {low, high}) {
            box->setDecimals(12);
            connect(box, &QDoubleSpinBox::valueChanged, this, edit);
        }
        connect(ui->plotCanvas, rangeSignal, this, [this, &axis, low, high, mode](double min, double max) {
            if (mode != ui->modeTabs->currentIndex()) return;
            axis.minVal = min;
            axis.maxVal = max;
            const QSignalBlocker blockLow(low), blockHigh(high);
            low->setValue(min);
            high->setValue(max);
        });
        edit();
    };
    bindAxis(0, ySettings2D_, cmbYType2D, checkYAutoExpand2D, checkYAutoShrink2D,
             doubleYMin2D, doubleYMax2D, &PlotCanvas::yAutoRangeUpdated);
    bindAxis(1, xSettings3D_, cmbXType, checkXAutoExpand, checkXAutoShrink,
             doubleXMin, doubleXMax, &PlotCanvas::xAutoRangeUpdated);
    bindAxis(1, ySettings3D_, cmbYType3D, checkYAutoExpand3D, checkYAutoShrink3D,
             doubleYMin3D, doubleYMax3D, &PlotCanvas::yAutoRangeUpdated);
    bindAxis(1, zSettings3D_, cmbZType, checkZAutoExpand, checkZAutoShrink,
             doubleZMin, doubleZMax, &PlotCanvas::zAutoRangeUpdated);

    // Style
    connect(cmbLineStyle,  &QComboBox::currentTextChanged, this, &PlottingManager::onStyleChanged);
    connect(spinLineWidth, qOverload<int>(&QSpinBox::valueChanged), this, &PlottingManager::onStyleChanged);
    connect(spinDashLength, qOverload<int>(&QSpinBox::valueChanged), this, &PlottingManager::onStyleChanged);
    connect(spinGapLength, qOverload<int>(&QSpinBox::valueChanged), this, &PlottingManager::onStyleChanged);
    connect(cmbScatterStyle, &QComboBox::currentTextChanged, this, &PlottingManager::onStyleChanged);
    connect(spinScatterSize, qOverload<int>(&QSpinBox::valueChanged), this, &PlottingManager::onStyleChanged);
    // Color pick handled in Signal Style section where the button is created

    // Cap time span by registry buffer duration
    if (doubleTimeSpan) doubleTimeSpan->setMaximum(registry_->bufferDurationSec());
    if (editTailTimeSpan) editTailTimeSpan->setMaximum(registry_->bufferDurationSec());
    connect(registry_, &PlotSignalRegistry::bufferDurationChanged, this, [this](double sec){
        if (doubleTimeSpan) {
            doubleTimeSpan->setMaximum(sec);
            if (doubleTimeSpan->value() > sec) doubleTimeSpan->setValue(sec);
        }
        if (editTailTimeSpan) {
            editTailTimeSpan->setMaximum(sec);
            if (editTailTimeSpan->value() > sec) editTailTimeSpan->setValue(sec);
        }
    });

    updateRefresh();
}

void PlottingManager::buildSettingsTree() {
    auto* tree = ui->treeSettings;
    // Reposition the other embedded panels once after all row heights settle.
    auto *relayout = new QTimer(tree);
    relayout->setSingleShot(true);
    connect(relayout, &QTimer::timeout, tree, &QTreeWidget::doItemsLayout);

    // Align labels across panels when the sidebar is wide enough.
    const int labelWidth = fontMetrics().horizontalAdvance(tr("Max Plot Rate (Hz):"));
    auto makeRow = [labelWidth](QWidget* parent, const QString& label, QWidget* control) -> QWidget* {
        return new SettingRow(parent, label, labelWidth, control);
    };

    tree->clear();
    tree->setIndentation(14);
    tree->setUniformRowHeights(false); // must be false for item widgets with variable height
    tree->setAnimated(false);
    tree->setColumnCount(1);
    // Ensure the single column always uses available horizontal space so embedded widgets don't leave a gap
    tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree->header()->setStretchLastSection(true);

    auto addSection = [&](const QString& title) -> QTreeWidgetItem* {
        auto* sec = new QTreeWidgetItem(tree);
        sec->setText(0, title);
        sec->setSizeHint(0, QSize(1, tree->fontMetrics().height() + 16));
        sec->setFirstColumnSpanned(true);
        sec->setExpanded(false);
        return sec;
    };

    

    groupSignalsSection = addSection(tr("Group Signals"));
    {
        auto *panel = new SettingsPanel(tree, relayout);
        auto *layout = new QVBoxLayout(panel);
        attitudeMode_ = new QComboBox(panel);
        attitudeMode_->addItems({"None", "Euler", "Quaternion"});
        connect(attitudeMode_, &QComboBox::activated, this, &PlottingManager::editGroupSignals);
        const QStringList labels = {"X", "Y", "Z", "Roll", "Pitch", "Yaw", "qx", "qy", "qz", "qw"};
        for (const auto &label : labels) {
            if (label == "Roll") layout->addWidget(makeRow(panel, tr("Attitude:"), attitudeMode_));
            auto *field = new QComboBox(panel);
            field->setPlaceholderText(tr("Select signal"));
            signalFields_.append(field);
            layout->addWidget(makeRow(panel, label + ":", field));
            connect(field, &QComboBox::activated, this, &PlottingManager::editGroupSignals);
        }
        bindingError_ = new QLabel(panel);
        bindingError_->setWordWrap(true);
        layout->addWidget(bindingError_);
        panel->attach(groupSignalsSection);
        groupSignalsSection->setHidden(true);
    }


    QTreeWidgetItem* upsec = addSection("Plot Update");
    {
        auto* cont = new SettingsPanel(tree, relayout);
        auto* v = new QVBoxLayout(cont);
        v->setContentsMargins(4,4,4,4);
        v->setSpacing(6);
        // Max plot rate
        spinMaxRate = new QSpinBox(cont);
        spinMaxRate->setRange(1, 240);
        spinMaxRate->setValue(60);
        spinMaxRate->setToolTip("Upper bound on plot refresh frequency. UI updates won’t exceed this rate.");
        chkForceUpdate = new QCheckBox("Force Max Update Rate", cont);
        chkForceUpdate->setChecked(true);
        chkForceUpdate->setToolTip("When enabled, the plot advances at the Max Plot Rate even if no new samples arrive (time window slides left).");
        // Clearing affects all windows, so keep it out of the quick controls.
        auto* btnClear = new QToolButton(cont);
        btnClear->setText("Clear Recorded Data");
        btnClear->setToolTip(tr("Erase recorded samples in all plots and reset the time origin."));
        v->addWidget(makeRow(cont, "Max Plot Rate (Hz):", spinMaxRate));
        v->addWidget(chkForceUpdate);
        v->addWidget(btnClear);
        cont->attach(upsec);
        // Wiring
        connect(btnClear, &QToolButton::clicked, this, [this]{ registry_->clearAllSamplesAndResetEpoch(); });
    }

    auto *exportSection = addSection(tr("Save image"));
    auto *exportPanel = new SettingsPanel(tree, relayout);
    overlay_->buildExportSettings(exportPanel);
    exportPanel->attach(exportSection);

    camera3DSection = addSection("3D Camera");
    {
        auto* cont = new SettingsPanel(tree, relayout);
        auto* v = new QVBoxLayout(cont);
        v->setContentsMargins(4,4,4,4);
        v->setSpacing(6);

        // Roll (rotation around X-axis / longitudinal)
        auto* spinRoll = new QSpinBox(cont);
        spinRoll->setRange(-180, 180);
        spinRoll->setValue(-115);
        spinRoll->setSuffix("°");
        spinRoll->setToolTip("Roll angle (rotation around X/longitudinal axis)");
        v->addWidget(makeRow(cont, "Roll:", spinRoll));

        // Pitch (rotation around Y-axis / lateral)
        auto* spinPitch = new QSpinBox(cont);
        spinPitch->setRange(-180, 180);
        spinPitch->setValue(77);
        spinPitch->setSuffix("°");
        spinPitch->setToolTip("Pitch angle (rotation around Y/lateral axis)");
        v->addWidget(makeRow(cont, "Pitch:", spinPitch));

        // Yaw (rotation around Z-axis / vertical)
        auto* spinYaw = new QSpinBox(cont);
        spinYaw->setRange(-180, 180);
        spinYaw->setValue(-176);
        spinYaw->setSuffix("°");
        spinYaw->setToolTip("Yaw angle (rotation around Z/vertical axis)");
        v->addWidget(makeRow(cont, "Yaw:", spinYaw));

        // Distance
        auto* spinDist = new QDoubleSpinBox(cont);
        spinDist->setRange(0.1, 20.0);
        spinDist->setValue(0.35);
        spinDist->setSingleStep(0.5);
        v->addWidget(makeRow(cont, "Distance:", spinDist));

        // Initialize camera orientation from spinbox values (convert Euler to quaternion internally)
        ui->plotCanvas->setCameraFromEuler(
            float(spinRoll->value()),
            float(spinPitch->value()),
            float(spinYaw->value())
        );
        ui->plotCanvas->setCameraDistance(spinDist->value());

        // Arcball visualization and tuning
        auto* arcballRow = new QWidget(cont);
        auto* arcballLayout = new QHBoxLayout(arcballRow); arcballLayout->setContentsMargins(0,0,0,0);
        auto* chkShowArcball = new QCheckBox("Show Arcball", arcballRow);
        chkShowArcball->setToolTip("Show the virtual arcball sphere used for mouse rotation");
        arcballLayout->addWidget(chkShowArcball);
        chkShowArcball->setCheckState(Qt::Checked);
        arcballLayout->addStretch(1);
        v->addWidget(arcballRow);

        // Arcball radius and sensitivity
        auto *spinRadius = new QDoubleSpinBox(cont);
        spinRadius->setRange(0.05, 1.0);
        spinRadius->setSingleStep(0.05);
        spinRadius->setValue(0.5);
        spinRadius->setToolTip("Arcball radius as fraction of the smaller canvas dimension (0.05..1.0)");
        auto *spinSens = new QDoubleSpinBox(cont);
        spinSens->setRange(0.01, 10.0);
        spinSens->setSingleStep(0.1);
        spinSens->setValue(1.0);
        spinSens->setToolTip("Multiplier for rotation speed produced by mouse drags (higher = faster)");
        v->addWidget(makeRow(cont, "Radius:", spinRadius));
        v->addWidget(makeRow(cont, "Sensitivity:", spinSens));

        auto *target = new QComboBox(cont);
        target->addItem(tr("Scene center"));
        cameraTarget_ = target;
        v->addWidget(makeRow(cont, "Target:", target));
        connect(ui->plotCanvas, &PlotCanvas::groupsChanged, target, [target](const QStringList& names) {
            const auto selected = target->currentData();
            QSignalBlocker block(target);
            target->clear();
            target->addItem(tr("Scene center"));
            for (const auto& name : names) target->addItem(tr("Follow %1").arg(name), name);
            target->setCurrentIndex(qMax(0, target->findData(selected)));
        });
        connect(target, &QComboBox::currentIndexChanged, this, [this, target] {
            ui->plotCanvas->setFollowGroup(target->currentData().toString());
        });
        target->setToolTip(tr("Follow the latest position of a group. Drag to rotate, Shift-drag to pan, scroll to zoom."));
        cont->attach(camera3DSection);

        camera3DSection->setHidden(true);

        // Wiring: user controls update the canvas (convert Euler to quaternion)
        auto updateCameraEuler = [this, spinRoll, spinPitch, spinYaw]() {
            ui->plotCanvas->setCameraFromEuler(
                float(spinRoll->value()),
                float(spinPitch->value()),
                float(spinYaw->value())
            );
        };
        connect(spinRoll, qOverload<int>(&QSpinBox::valueChanged), this, updateCameraEuler);
        connect(spinPitch, qOverload<int>(&QSpinBox::valueChanged), this, updateCameraEuler);
        connect(spinYaw, qOverload<int>(&QSpinBox::valueChanged), this, updateCameraEuler);

        connect(spinDist, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double value){
            ui->plotCanvas->setCameraDistance(value);
        });

        // Arcball wiring
        connect(chkShowArcball, &QCheckBox::toggled, this, [this](bool on){ ui->plotCanvas->setShowArcball(on); });
        connect(spinRadius, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double v){ ui->plotCanvas->setArcballRadius(v); });
        connect(spinSens, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double v){ ui->plotCanvas->setArcballSensitivity(v); });


        // And make the UI reflect changes made via mouse interaction (convert quaternion to Euler for display)
        connect(ui->plotCanvas, &PlotCanvas::cameraChanged, this, [this, spinRoll, spinPitch, spinYaw, spinDist](const QQuaternion& quat, float dist){
            // Convert quaternion to Euler angles for UI display
            float roll, pitch, yaw;
            ui->plotCanvas->getCameraEuler(roll, pitch, yaw);
            
            // Block signals to avoid feedback loop when setting values programmatically
            spinRoll->blockSignals(true); spinPitch->blockSignals(true); spinYaw->blockSignals(true); spinDist->blockSignals(true);
            spinRoll->setValue(int(std::lround(roll)));
            spinPitch->setValue(int(std::lround(pitch)));
            spinYaw->setValue(int(std::lround(yaw)));
            spinDist->setValue(dist);
            spinRoll->blockSignals(false); spinPitch->blockSignals(false); spinYaw->blockSignals(false); spinDist->blockSignals(false);
        });

        connect(overlay_, &PlotOverlay::resetCamera, this, [this, target] {
            target->setCurrentIndex(0);
            ui->plotCanvas->resetCamera();
        });
    }

    // Coordinate System section (3D only) - small tab with a checkbox to toggle corner axes
    coordinateSection = addSection("Coordinate System");
    {
        auto* cont = new SettingsPanel(tree, relayout);
        auto* v = new QVBoxLayout(cont);
        v->setContentsMargins(4,4,4,4);
        v->setSpacing(6);

        auto* chkShowCornerAxes = new QCheckBox("Show Corner Axes", cont);
        chkShowCornerAxes->setToolTip("Show a small inertial XYZ frame in the bottom-right corner of 3D plots.");
        // Initialize from canvas state
        if (ui && ui->plotCanvas) chkShowCornerAxes->setChecked(ui->plotCanvas->showCornerAxes());
        v->addWidget(chkShowCornerAxes);

        auto* chkShowCenterAxes = new QCheckBox("Show Center Axes", cont);
        chkShowCenterAxes->setToolTip("Show a small inertial XYZ frame at the world origin (0,0,0) projected into the 3D plot.");
        if (ui && ui->plotCanvas) chkShowCenterAxes->setChecked(ui->plotCanvas->showCenterAxes());
        v->addWidget(chkShowCenterAxes);

        auto* chkProportionalAxes = new QCheckBox("Proportional Axes", cont);
        chkProportionalAxes->setToolTip("Scale axis lengths proportionally to their data ranges, creating a proper bounding box visualization.");
        if (ui && ui->plotCanvas) chkProportionalAxes->setChecked(ui->plotCanvas->proportionalAxes());
        v->addWidget(chkProportionalAxes);

        cont->attach(coordinateSection);

        // Wiring
        connect(chkShowCornerAxes, &QCheckBox::toggled, this, [this](bool on){ if (ui && ui->plotCanvas) ui->plotCanvas->setShowCornerAxes(on); });
        connect(chkShowCenterAxes, &QCheckBox::toggled, this, [this](bool on){ if (ui && ui->plotCanvas) ui->plotCanvas->setShowCenterAxes(on); });
        connect(chkProportionalAxes, &QCheckBox::toggled, this, [this](bool on){ if (ui && ui->plotCanvas) ui->plotCanvas->setProportionalAxes(on); });

    }

    // Group Style section (3D only, visible when a 3D group is selected)
    groupStyleSection = addSection("Group Style");
    {
        auto* cont = new SettingsPanel(tree, relayout);
        auto* v = new QVBoxLayout(cont);
        v->setContentsMargins(4,4,4,4);
        v->setSpacing(6);

        // Head subgroup
        auto* headBox = new QGroupBox("Head", cont);
        auto* headL = new QVBoxLayout(headBox);
        headBox->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        // head color swatch + pick button (row so label+control can be hidden together)
        headColorRow = new QWidget(headBox);
        {
            auto* row = headColorRow;
            auto* h = new QHBoxLayout(row); h->setContentsMargins(0,0,0,0);
            h->setSpacing(8);
            auto* lbl = new QLabel("Head Color:", row); lbl->setMinimumWidth(labelWidth);
            headColorDot = new QWidget(row); headColorDot->setFixedSize(16,16); headColorDot->setStyleSheet("border-radius:8px; border:1px solid palette(dark);");
            btnHeadPickColor = new QToolButton(row); btnHeadPickColor->setText("Pick…"); btnHeadPickColor->setToolTip("Pick head point color");
            h->addWidget(lbl); h->addWidget(headColorDot); h->addWidget(btnHeadPickColor); h->addStretch(1);
            headL->addWidget(row);
        }
        cmbHeadPointStyle = new QComboBox(headBox);
        cmbHeadPointStyle->addItems({"None","Circle","Cross","Square","Diamond","Axes"});
        spinHeadPointSize = new QSpinBox(headBox); spinHeadPointSize->setRange(1, 40); spinHeadPointSize->setValue(6);
        headPointSizeRow = makeRow(headBox, "Point Size:", spinHeadPointSize);
        headL->addWidget(makeRow(headBox, "Point Style:", cmbHeadPointStyle));
        headL->addWidget(headPointSizeRow);

        // Tail subgroup
        auto* tailBox = new QGroupBox("Tail", cont);
        auto* tailL = new QVBoxLayout(tailBox);
        tailBox->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        chkTailEnable = new QCheckBox("Enable Time History", tailBox);
        chkTailEnable->setChecked(true);
        editTailTimeSpan = new QDoubleSpinBox(tailBox);
        editTailTimeSpan->setRange(0.0, registry_->bufferDurationSec());
        editTailTimeSpan->setDecimals(2);
        editTailTimeSpan->setSingleStep(0.5);
        editTailTimeSpan->setSuffix(" s");
        editTailTimeSpan->setToolTip("Tail time span in seconds");
        // tail color swatch + pick button (as a row so the label can hide)
        tailPointColorRow = new QWidget(tailBox);
        {
            auto* r = tailPointColorRow;
            auto* h = new QHBoxLayout(r); h->setContentsMargins(0,0,0,0); h->setSpacing(8);
            auto* lbl = new QLabel("Tail Point Color:", r); lbl->setMinimumWidth(labelWidth);
            tailColorDot = new QWidget(r); tailColorDot->setFixedSize(16,16); tailColorDot->setStyleSheet("border-radius:8px; border:1px solid palette(dark);");
            btnTailPickColor = new QToolButton(r); btnTailPickColor->setText("Pick…"); btnTailPickColor->setToolTip("Pick tail point color");
            h->addWidget(lbl); h->addWidget(tailColorDot); h->addWidget(btnTailPickColor); h->addStretch(1);
            // row will be added later in the correct order
        }
        cmbTailPointStyle = new QComboBox(tailBox); cmbTailPointStyle->addItems({"None","Circle","Cross","Square","Diamond"});
        spinTailPointSize = new QSpinBox(tailBox); spinTailPointSize->setRange(1, 40); spinTailPointSize->setValue(3);
        // Allow independent control for points and lines. Use "None" to hide either.

        // Tail trajectory style (line color swatch + pick) as a row so the label can hide
        tailLineColorRow = new QWidget(tailBox);
        {
            auto* r = tailLineColorRow;
            auto* h = new QHBoxLayout(r); h->setContentsMargins(0,0,0,0); h->setSpacing(8);
            auto* lbl = new QLabel("Tail Line Color:", r); lbl->setMinimumWidth(labelWidth);
            tailLineColorDot = new QWidget(r); tailLineColorDot->setFixedSize(16,16); tailLineColorDot->setStyleSheet("border-radius:8px; border:1px solid palette(dark);");
            btnTailLinePickColor = new QToolButton(r); btnTailLinePickColor->setText("Pick…"); btnTailLinePickColor->setToolTip("Pick tail line color");
            h->addWidget(lbl); h->addWidget(tailLineColorDot); h->addWidget(btnTailLinePickColor); h->addStretch(1);
            // row will be added later in the correct order
        }
        cmbTailLineStyle = new QComboBox(tailBox); cmbTailLineStyle->addItems({"None","Solid","Dash","Double Dash","Dash-Dot","Dash-Dot-Dot"});
        spinTailLineWidth = new QSpinBox(tailBox); spinTailLineWidth->setRange(1, 10); spinTailLineWidth->setValue(2);
        // Dash/gap controls (mirror 2D dash controls)
        spinTailDashLength = new QSpinBox(tailBox); spinTailDashLength->setRange(1, 20); spinTailDashLength->setValue(5);
        spinTailGapLength = new QSpinBox(tailBox); spinTailGapLength->setRange(1, 20); spinTailGapLength->setValue(3);
        tailDashLengthRow = makeRow(tailBox, "Dash Length:", spinTailDashLength);
        tailGapLengthRow = makeRow(tailBox, "Gap Length:", spinTailGapLength);


        tailL->addWidget(chkTailEnable);
        // Create persistent rows so label+control can be hidden together
        tailTimeSpanRow = makeRow(tailBox, "Time Span:", editTailTimeSpan);
        tailL->addWidget(tailTimeSpanRow);
            // Insert Tail Point Color row immediately before point style
        tailL->addWidget(tailPointColorRow);
        tailPointStyleRow = makeRow(tailBox, "Point Style:", cmbTailPointStyle);
        tailL->addWidget(tailPointStyleRow);
        tailPointSizeRow = makeRow(tailBox, "Point Size:", spinTailPointSize);
        tailL->addWidget(tailPointSizeRow);
            // Insert Tail Line Color row immediately before line style
        tailL->addWidget(tailLineColorRow);
        tailLineStyleRow = makeRow(tailBox, "Line Style:", cmbTailLineStyle);
        tailL->addWidget(tailLineStyleRow);
        tailLineWidthRow = makeRow(tailBox, "Line Width:", spinTailLineWidth);
        tailL->addWidget(tailLineWidthRow);
        tailL->addWidget(tailDashLengthRow);
        tailL->addWidget(tailGapLengthRow);

        v->addWidget(headBox);
        v->addWidget(tailBox);

        cont->attach(groupStyleSection);

        // Initially hidden (only show in 3D mode when a group is selected)
        groupStyleSection->setHidden(true);

        // Wiring: color pickers
        connect(btnHeadPickColor, &QToolButton::clicked, this, [this]{ QColor c = QColorDialog::getColor(Qt::white, this, "Select Head Color"); if (c.isValid()) { if (selectedGroupIndex_ >=0 && selectedGroupIndex_ < groups3D_.size()) { groups3D_[selectedGroupIndex_].headColor = c; ui->plotCanvas->setGroups3D(groups3D_); } if (headColorDot) headColorDot->setStyleSheet(QString("border-radius:8px; border:1px solid palette(dark); background:%1;").arg(c.name())); } });
        connect(btnTailPickColor, &QToolButton::clicked, this, [this]{ QColor c = QColorDialog::getColor(Qt::white, this, "Select Tail Point Color"); if (c.isValid()) { if (selectedGroupIndex_ >=0 && selectedGroupIndex_ < groups3D_.size()) { groups3D_[selectedGroupIndex_].tailPointColor = c; ui->plotCanvas->setGroups3D(groups3D_); } if (tailColorDot) tailColorDot->setStyleSheet(QString("border-radius:8px; border:1px solid palette(dark); background:%1;").arg(c.name())); } });
        connect(btnTailLinePickColor, &QToolButton::clicked, this, [this]{ QColor c = QColorDialog::getColor(Qt::white, this, "Select Tail Line Color"); if (c.isValid()) { if (selectedGroupIndex_ >=0 && selectedGroupIndex_ < groups3D_.size()) { groups3D_[selectedGroupIndex_].tailLineColor = c; ui->plotCanvas->setGroups3D(groups3D_); } if (tailLineColorDot) tailLineColorDot->setStyleSheet(QString("border-radius:8px; border:1px solid palette(dark); background:%1;").arg(c.name())); } });

        // Wire checkbox to enable/disable tail and toggle visibility of tail controls
        connect(chkTailEnable, &QCheckBox::toggled, this, [this](bool on){
            if (selectedGroupIndex_ >=0 && selectedGroupIndex_ < groups3D_.size()) {
                groups3D_[selectedGroupIndex_].tailEnabled = on;
                ui->plotCanvas->setGroups3D(groups3D_);
            }
            updateGroupStyleRows();
        });

        // Other tail control wiring: when changed, update groups3D_ and notify canvas
        // When the spin value changes, update the group's tailTimeSpanSec and notify the canvas
        connect(editTailTimeSpan, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double val){ if (selectedGroupIndex_>=0 && selectedGroupIndex_ < groups3D_.size()) { groups3D_[selectedGroupIndex_].tailTimeSpanSec = val; ui->plotCanvas->setGroups3D(groups3D_); } });
        connect(cmbTailPointStyle, &QComboBox::currentTextChanged, this, [this](const QString&){ if (selectedGroupIndex_>=0 && selectedGroupIndex_ < groups3D_.size()) { groups3D_[selectedGroupIndex_].tailPointStyle = cmbTailPointStyle->currentText(); ui->plotCanvas->setGroups3D(groups3D_); } });
        connect(spinTailPointSize, qOverload<int>(&QSpinBox::valueChanged), this, [this](int){ if (selectedGroupIndex_>=0 && selectedGroupIndex_ < groups3D_.size()) { groups3D_[selectedGroupIndex_].tailPointSize = spinTailPointSize->value(); ui->plotCanvas->setGroups3D(groups3D_); } });
        connect(cmbTailPointStyle, &QComboBox::currentTextChanged, this, &PlottingManager::updateGroupStyleRows);
        connect(cmbTailLineStyle, &QComboBox::currentTextChanged, this, [this](const QString&){
            if (selectedGroupIndex_>=0 && selectedGroupIndex_ < groups3D_.size()) { groups3D_[selectedGroupIndex_].tailLineStyle = cmbTailLineStyle->currentText(); ui->plotCanvas->setGroups3D(groups3D_); }
            updateGroupStyleRows();
        });
        connect(spinTailLineWidth, qOverload<int>(&QSpinBox::valueChanged), this, [this](int){ if (selectedGroupIndex_>=0 && selectedGroupIndex_ < groups3D_.size()) { groups3D_[selectedGroupIndex_].tailLineWidth = spinTailLineWidth->value(); ui->plotCanvas->setGroups3D(groups3D_); } });
        connect(spinTailDashLength, qOverload<int>(&QSpinBox::valueChanged), this, [this](int v){ if (selectedGroupIndex_>=0 && selectedGroupIndex_ < groups3D_.size()) { groups3D_[selectedGroupIndex_].tailDashLength = v; ui->plotCanvas->setGroups3D(groups3D_); } });
        connect(spinTailGapLength, qOverload<int>(&QSpinBox::valueChanged), this, [this](int v){ if (selectedGroupIndex_>=0 && selectedGroupIndex_ < groups3D_.size()) { groups3D_[selectedGroupIndex_].tailGapLength = v; ui->plotCanvas->setGroups3D(groups3D_); } });

        // Head controls wiring
        connect(cmbHeadPointStyle, &QComboBox::currentTextChanged, this, [this](const QString&){ 
            const QString style = cmbHeadPointStyle->currentText();
            if (selectedGroupIndex_>=0 && selectedGroupIndex_ < groups3D_.size()) {
                groups3D_[selectedGroupIndex_].headPointStyle = style; 
                ui->plotCanvas->setGroups3D(groups3D_);
            }
            updateGroupStyleRows();
        });
        connect(spinHeadPointSize, qOverload<int>(&QSpinBox::valueChanged), this, [this](int){ if (selectedGroupIndex_>=0 && selectedGroupIndex_ < groups3D_.size()) { groups3D_[selectedGroupIndex_].headPointSize = spinHeadPointSize->value(); ui->plotCanvas->setGroups3D(groups3D_); } });
    }

    // X-Axis section
    auto addTitle = [&](QVBoxLayout *layout, PlotCanvas::PlotMode mode, Qt::Axis axis) {
        auto *parent = layout->parentWidget();
        auto *field = new QLineEdit(parent);
        axisLabels_[mode][axis] = field;
        const auto letter = QStringLiteral("XYZ").at(axis);
        field->setObjectName(QString("axis%1Label%2D").arg(letter).arg(mode == PlotCanvas::Mode2D ? 2 : 3));
        field->setClearButtonEnabled(true);
        layout->addWidget(makeRow(parent, tr("%1 Label:").arg(letter), field));
        connect(field, &QLineEdit::textChanged, this, [this, mode, axis](const QString &text) {
            if (ui->plotCanvas->plotMode() == mode) ui->plotCanvas->setAxisTitle(axis, text);
        });
    };
    QTreeWidgetItem* xsec = addSection("X-Axis");
    {
        // Build two separate container widgets: one for 2D (time controls) and one for 3D (manual X controls).
        // 2D widget
        auto* cont2D = new SettingsPanel(tree, relayout);
        auto* v2D = new QVBoxLayout(cont2D);
        v2D->setContentsMargins(4,4,4,4); v2D->setSpacing(6);
        addTitle(v2D, PlotCanvas::Mode2D, Qt::XAxis);
        doubleTimeSpan = new QDoubleSpinBox(cont2D);
        doubleTimeSpan->setRange(0.1, 3600.0);
        doubleTimeSpan->setDecimals(2);
        doubleTimeSpan->setValue(10.0);
        doubleTimeSpan->setToolTip("Visible time window span. Older data scrolls off to the left.");
        cmbTimeUnits = new QComboBox(cont2D);
        cmbTimeUnits->addItems({"seconds", "milli-seconds", "nano-seconds"});
        cmbTimeUnits->setToolTip("Display unit for X axis labels (affects labeling only).");
        v2D->addWidget(makeRow(cont2D, "Time Span:", doubleTimeSpan));
        v2D->addWidget(makeRow(cont2D, "Time Units:", cmbTimeUnits));

        // 3D/manual X widget
        auto* cont3D = new SettingsPanel(tree, relayout);
        auto* v3D = new QVBoxLayout(cont3D);
        v3D->setContentsMargins(4,4,4,4); v3D->setSpacing(6);
        cmbXType = new QComboBox(cont3D);
        addTitle(v3D, PlotCanvas::Mode3D, Qt::XAxis);
        cmbXType->addItems({"Linear", "Log"});
        cmbXType->setCurrentIndex(xSettings3D_.logScale ? 1 : 0);
        auto* rowAutoX = new QWidget(cont3D);
        auto* hAutoX = new QHBoxLayout(rowAutoX);
        hAutoX->setContentsMargins(0,0,0,0);
        hAutoX->setSpacing(12);
        auto* lblAutoX = new QLabel("Auto:", rowAutoX);
        lblAutoX->setToolTip("Autoscale behavior: Expand grows outward; Shrink tightens inward. Uncheck both for manual min/max.");
        checkXAutoExpand = new QCheckBox("Expand", rowAutoX);
        checkXAutoExpand->setChecked(xSettings3D_.autoExpand);
        checkXAutoShrink = new QCheckBox("Shrink", rowAutoX);
        checkXAutoShrink->setChecked(xSettings3D_.autoShrink);
        hAutoX->addWidget(lblAutoX);
        hAutoX->addWidget(checkXAutoExpand);
        hAutoX->addWidget(checkXAutoShrink);
        hAutoX->addStretch(1);
        doubleXMin = new SciDoubleSpinBox(cont3D);
        doubleXMin->setRange(-1e9, 1e9);
        doubleXMin->setValue(xSettings3D_.minVal);
        doubleXMax = new SciDoubleSpinBox(cont3D);
        doubleXMax->setRange(-1e9, 1e9);
        doubleXMax->setValue(xSettings3D_.maxVal);
        cmbXType->setToolTip("Linear or logarithmic X axis. Log requires positive values.");
        v3D->addWidget(makeRow(cont3D, "Type:", cmbXType));
        doubleXMax->setToolTip("Upper X limit when manual scaling is active.");
        doubleXMin->setToolTip("Lower X limit when manual scaling is active.");
        v3D->addWidget(rowAutoX);
        v3D->addWidget(makeRow(cont3D, "X Max:", doubleXMax));
        v3D->addWidget(makeRow(cont3D, "X Min:", doubleXMin));
        // X ticks, visibility, scientific
        spinXTicks = new QSpinBox(cont3D); spinXTicks->setRange(0, 20); spinXTicks->setValue(0);
        spinXTicks->setToolTip("Override automatic X tick count (0 keeps auto).");
        chkShowXTicks = new QCheckBox("Show tick labels", cont3D);
        chkShowXTicks->setChecked(true);
        chkShowXTicks->setToolTip("Show or hide X axis tick marks and labels.");
        chkSciX = new QCheckBox("Use scientific notation", cont3D); chkSciX->setChecked(false);
        chkSciX->setToolTip("Display X axis tick labels in scientific notation (e.g., 1.5E3). Also formats min/max fields.");
        v3D->addWidget(makeRow(cont3D, "X ticks (0=auto):", spinXTicks));
        v3D->addWidget(chkShowXTicks);
        v3D->addWidget(chkSciX);

        // Create two tree items and insert both; we'll show/hide per-mode
        xAxis2DItem = cont2D->attach(xsec);
        xAxis3DItem = cont3D->attach(xsec);

        // Initially show only 2D
        xAxis2DItem->setHidden(false);
        xAxis3DItem->setHidden(true);

        // Wiring for X extras
        connect(spinXTicks, qOverload<int>(&QSpinBox::valueChanged), this, [this](int){ int nx = spinXTicks->value(); if (nx <= 0) nx = -1; ui->plotCanvas->setTickCounts(nx, (spinYTicks ? (spinYTicks->value()<=0 ? -1 : spinYTicks->value()) : -1)); });
        connect(chkShowXTicks, &QCheckBox::toggled, this, [this](bool on){ ui->plotCanvas->setShowXTicks(on); });
        connect(chkSciX, &QCheckBox::toggled, this, [this](bool on){
            ui->plotCanvas->setScientificTicksX(on);
            doubleXMin->setScientific(on);
            doubleXMax->setScientific(on);
            ui->plotCanvas->requestRepaint();
        });

    }

    // Y-Axis section
    QTreeWidgetItem* ysec = addSection("Y-Axis");
    {
        // Build two separate containers for 2D and 3D Y settings so we can swap them cleanly
        auto* cont2D = new SettingsPanel(tree, relayout);
        auto* v2D = new QVBoxLayout(cont2D);
        v2D->setContentsMargins(4,4,4,4);
        v2D->setSpacing(6);
        addTitle(v2D, PlotCanvas::Mode2D, Qt::YAxis);
        cmbYType2D = new QComboBox(cont2D);
        cmbYType2D->addItems({"Linear", "Log"});
        auto* rowAuto2D = new QWidget(cont2D);
        auto* hAuto2D = new QHBoxLayout(rowAuto2D);
        hAuto2D->setContentsMargins(0,0,0,0);
        hAuto2D->setSpacing(12);
        auto* lblAuto2D = new QLabel("Auto:", rowAuto2D);
        lblAuto2D->setToolTip("Autoscale behavior: Expand grows outward; Shrink tightens inward. Uncheck both for manual min/max.");
        checkYAutoExpand2D = new QCheckBox("Expand", rowAuto2D);
        checkYAutoExpand2D->setChecked(ySettings2D_.autoExpand);
        checkYAutoShrink2D = new QCheckBox("Shrink", rowAuto2D);
        checkYAutoShrink2D->setChecked(ySettings2D_.autoShrink);
        hAuto2D->addWidget(lblAuto2D);
        hAuto2D->addWidget(checkYAutoExpand2D);
        hAuto2D->addWidget(checkYAutoShrink2D);
        hAuto2D->addStretch(1);
        doubleYMin2D = new SciDoubleSpinBox(cont2D);
        doubleYMin2D->setRange(-1e9, 1e9);
        doubleYMin2D->setValue(ySettings2D_.minVal);
        doubleYMax2D = new SciDoubleSpinBox(cont2D);
        doubleYMax2D->setRange(-1e9, 1e9);
        doubleYMax2D->setValue(ySettings2D_.maxVal);
        cmbYType2D->setToolTip("Linear or logarithmic Y axis for 2D plots. Log requires positive values.");
        v2D->addWidget(makeRow(cont2D, "Type:", cmbYType2D));
        doubleYMax2D->setToolTip("Upper Y limit when manual scaling is active (2D).");
        doubleYMin2D->setToolTip("Lower Y limit when manual scaling is active (2D).");
        v2D->addWidget(rowAuto2D);
        v2D->addWidget(makeRow(cont2D, "Y Max:", doubleYMax2D));
        v2D->addWidget(makeRow(cont2D, "Y Min:", doubleYMin2D));

        // 3D controls
        auto* cont3D = new SettingsPanel(tree, relayout);
        auto* v3D = new QVBoxLayout(cont3D);
        v3D->setContentsMargins(4,4,4,4);
        v3D->setSpacing(6);
        addTitle(v3D, PlotCanvas::Mode3D, Qt::YAxis);
        cmbYType3D = new QComboBox(cont3D);
        cmbYType3D->addItems({"Linear", "Log"});
        cmbYType3D->setCurrentIndex(ySettings3D_.logScale ? 1 : 0);
        auto* rowAuto3D = new QWidget(cont3D);
        auto* hAuto3D = new QHBoxLayout(rowAuto3D);
        hAuto3D->setContentsMargins(0,0,0,0);
        hAuto3D->setSpacing(12);
        auto* lblAuto3D = new QLabel("Auto:", rowAuto3D);
        lblAuto3D->setToolTip("Autoscale behavior: Expand grows outward; Shrink tightens inward. Uncheck both for manual min/max.");
        checkYAutoExpand3D = new QCheckBox("Expand", rowAuto3D);
        checkYAutoExpand3D->setChecked(ySettings3D_.autoExpand);
        checkYAutoShrink3D = new QCheckBox("Shrink", rowAuto3D);
        checkYAutoShrink3D->setChecked(ySettings3D_.autoShrink);
        hAuto3D->addWidget(lblAuto3D);
        hAuto3D->addWidget(checkYAutoExpand3D);
        hAuto3D->addWidget(checkYAutoShrink3D);
        hAuto3D->addStretch(1);
        doubleYMin3D = new SciDoubleSpinBox(cont3D);
        doubleYMin3D->setRange(-1e9, 1e9);
        doubleYMin3D->setValue(ySettings3D_.minVal);
        doubleYMax3D = new SciDoubleSpinBox(cont3D);
        doubleYMax3D->setRange(-1e9, 1e9);
        doubleYMax3D->setValue(ySettings3D_.maxVal);
        cmbYType3D->setToolTip("Linear or logarithmic Y axis for 3D plots. Log requires positive values.");
        v3D->addWidget(makeRow(cont3D, "Type:", cmbYType3D));
        doubleYMax3D->setToolTip("Upper Y limit when manual scaling is active (3D).");
        doubleYMin3D->setToolTip("Lower Y limit when manual scaling is active (3D).");
        v3D->addWidget(rowAuto3D);
        v3D->addWidget(makeRow(cont3D, "Y Max:", doubleYMax3D));
        v3D->addWidget(makeRow(cont3D, "Y Min:", doubleYMin3D));
        // Y ticks, visibility, scientific
        spinYTicks = new QSpinBox(cont3D); spinYTicks->setRange(0, 20); spinYTicks->setValue(0);
        spinYTicks->setToolTip("Override automatic Y tick count (0 keeps auto).");
        chkShowYTicks = new QCheckBox("Show tick labels", cont3D);
        chkShowYTicks->setChecked(true);
        chkShowYTicks->setToolTip("Show or hide Y axis tick marks and labels.");
        chkSciY = new QCheckBox("Use scientific notation", cont3D); chkSciY->setChecked(false);
        chkSciY->setToolTip("Display Y axis tick labels in scientific notation (e.g., 1.5E3). Also formats min/max fields.");
        v3D->addWidget(makeRow(cont3D, "Y ticks (0=auto):", spinYTicks));
        v3D->addWidget(chkShowYTicks);
        v3D->addWidget(chkSciY);

        // Insert items into the tree: two mode-specific items (no more shared extras)
        yAxis2DItem = cont2D->attach(ysec);
        yAxis3DItem = cont3D->attach(ysec);

        // Initially show 2D controls only
        yAxis2DItem->setHidden(false);
        yAxis3DItem->setHidden(true);

        // Wiring for shared Y extras
        connect(spinYTicks, qOverload<int>(&QSpinBox::valueChanged), this, [this](int){ int ny = spinYTicks->value(); if (ny <= 0) ny = -1; ui->plotCanvas->setTickCounts((spinXTicks ? (spinXTicks->value()<=0 ? -1 : spinXTicks->value()) : -1), ny); });
        connect(chkShowYTicks, &QCheckBox::toggled, this, [this](bool on){ ui->plotCanvas->setShowYTicks(on); });
        connect(chkSciY, &QCheckBox::toggled, this, [this](bool on) {
            ui->plotCanvas->setScientificTicksY(on);
            const bool is2D = ui->modeTabs->currentIndex() == 0;
            (is2D ? doubleYMin2D : doubleYMin3D)->setScientific(on);
            (is2D ? doubleYMax2D : doubleYMax3D)->setScientific(on);
            ui->plotCanvas->requestRepaint();
        });
    }

    // Z-Axis section (shown only in 3D mode)
    zAxisSection = addSection("Z-Axis");
    {
        auto* cont = new SettingsPanel(tree, relayout);
        auto* v = new QVBoxLayout(cont);
        v->setContentsMargins(4,4,4,4);
        v->setSpacing(6);
        
        addTitle(v, PlotCanvas::Mode3D, Qt::ZAxis);

        cmbZType = new QComboBox(cont);
        cmbZType->addItems({"Linear", "Log"});
        cmbZType->setCurrentIndex(zSettings3D_.logScale ? 1 : 0);
        auto* rowAutoZ = new QWidget(cont);
        auto* hAutoZ = new QHBoxLayout(rowAutoZ);
        hAutoZ->setContentsMargins(0,0,0,0);
        hAutoZ->setSpacing(12);
        auto* lblAutoZ = new QLabel("Auto:", rowAutoZ);
        lblAutoZ->setToolTip("Autoscale behavior: Expand grows outward; Shrink tightens inward. Uncheck both for manual min/max.");
        checkZAutoExpand = new QCheckBox("Expand", rowAutoZ);
        checkZAutoExpand->setChecked(zSettings3D_.autoExpand);
        checkZAutoShrink = new QCheckBox("Shrink", rowAutoZ);
        checkZAutoShrink->setChecked(zSettings3D_.autoShrink);
        hAutoZ->addWidget(lblAutoZ);
        hAutoZ->addWidget(checkZAutoExpand);
        hAutoZ->addWidget(checkZAutoShrink);
        hAutoZ->addStretch(1);
        doubleZMin = new SciDoubleSpinBox(cont);
        doubleZMin->setRange(-1e9, 1e9);
        doubleZMin->setValue(zSettings3D_.minVal);
        doubleZMax = new SciDoubleSpinBox(cont);
        doubleZMax->setRange(-1e9, 1e9);
        doubleZMax->setValue(zSettings3D_.maxVal);
        cmbZType->setToolTip("Linear or logarithmic Z axis. Log requires positive values.");
        v->addWidget(makeRow(cont, "Type:", cmbZType));
        doubleZMax->setToolTip("Upper Z limit when manual scaling is active.");
        doubleZMin->setToolTip("Lower Z limit when manual scaling is active.");
        v->addWidget(rowAutoZ);
        v->addWidget(makeRow(cont, "Z Max:", doubleZMax));
        v->addWidget(makeRow(cont, "Z Min:", doubleZMin));
        // Z ticks, visibility, scientific
        spinZTicks = new QSpinBox(cont); spinZTicks->setRange(0, 20); spinZTicks->setValue(0);
        spinZTicks->setToolTip("Override automatic Z tick count (0 keeps auto).");
        chkShowZTicks = new QCheckBox("Show tick labels", cont); chkShowZTicks->setChecked(true);
        chkShowZTicks->setToolTip("Show or hide Z axis tick marks and labels.");
        chkSciZ = new QCheckBox("Use scientific notation", cont); chkSciZ->setChecked(false);
        chkSciZ->setToolTip("Display Z axis tick labels in scientific notation (e.g., 1.5E3). Also formats min/max fields.");
        v->addWidget(makeRow(cont, "Z ticks (0=auto):", spinZTicks));
        v->addWidget(chkShowZTicks);
        v->addWidget(chkSciZ);
        cont->attach(zAxisSection);
        // Initially hide Z-axis section (shown only in 3D mode)
        zAxisSection->setHidden(true);
        // Wiring for Z extras
        connect(spinZTicks, qOverload<int>(&QSpinBox::valueChanged), this, [this](int){ int nz = spinZTicks->value(); if (nz <= 0) nz = -1; ui->plotCanvas->setTickCountZ(nz); });
        connect(chkShowZTicks, &QCheckBox::toggled, this, [this](bool on){ ui->plotCanvas->setShowZTicks(on); });
        connect(chkSciZ, &QCheckBox::toggled, this, [this](bool on){
            ui->plotCanvas->setScientificTicksZ(on);
            doubleZMin->setScientific(on);
            doubleZMax->setScientific(on);
            ui->plotCanvas->requestRepaint();
        });
    }

    // Signal Style section
    signalStyleSection = addSection("Signal Style");
    {
        auto* cont = new SettingsPanel(tree, relayout);
        auto* v = new QVBoxLayout(cont);
        v->setContentsMargins(4,4,4,4);
        v->setSpacing(6);

        // Plot type selector
        cmbPlotType = new QComboBox(cont);
        cmbPlotType->addItems({"Line Plot", "Scatter Plot"});
        cmbPlotType->setToolTip("Choose between line plot (connected points) or scatter plot (individual points).");
        v->addWidget(makeRow(cont, "Plot Type:", cmbPlotType));

        // Line plot settings
        auto* lineGroup = new QGroupBox("Line Settings", cont);
        auto* lineLayout = new QVBoxLayout(lineGroup);
        cmbLineStyle = new QComboBox(cont);
        cmbLineStyle->addItems({"Solid", "Dash", "Double Dash", "Dash-Dot", "Dash-Dot-Dot"});
        cmbLineStyle->setToolTip("Line style for connected plots.");
        spinLineWidth = new QSpinBox(cont);
        spinLineWidth->setRange(1, 10);
        spinLineWidth->setValue(2);
        spinLineWidth->setToolTip("Line thickness.");
        spinDashLength = new QSpinBox(cont);
        spinDashLength->setRange(1, 20);
        spinDashLength->setValue(5);
        spinDashLength->setToolTip("Length of dashes in pixels.");
        spinGapLength = new QSpinBox(cont);
        spinGapLength->setRange(1, 20);
        spinGapLength->setValue(3);
        spinGapLength->setToolTip("Length of gaps between dashes in pixels.");
        lineLayout->addWidget(makeRow(cont, "Line Style:", cmbLineStyle));
        lineLayout->addWidget(makeRow(cont, "Line Width:", spinLineWidth));
        dashLengthRow = makeRow(cont, "Dash Length:", spinDashLength);
        lineLayout->addWidget(dashLengthRow);
        gapLengthRow = makeRow(cont, "Gap Length:", spinGapLength);
        lineLayout->addWidget(gapLengthRow);

        // Scatter plot settings
        auto* scatterGroup = new QGroupBox("Scatter Settings", cont);
        auto* scatterLayout = new QVBoxLayout(scatterGroup);
        cmbScatterStyle = new QComboBox(cont);
        cmbScatterStyle->addItems({"Circle", "Square", "Triangle", "Cross", "Plus"});
        cmbScatterStyle->setToolTip("Shape for scatter plot points.");
        spinScatterSize = new QSpinBox(cont);
        spinScatterSize->setRange(1, 20);
        spinScatterSize->setValue(4);
        spinScatterSize->setToolTip("Size of scatter plot points.");
        scatterLayout->addWidget(makeRow(cont, "Point Style:", cmbScatterStyle));
        scatterLayout->addWidget(makeRow(cont, "Point Size:", spinScatterSize));

        // Color settings (shared)
        lineColorDot = new QWidget(cont);
        lineColorDot->setFixedSize(16, 16);
        lineColorDot->setStyleSheet("border-radius: 8px; border: 1px solid palette(dark);");
        {
            auto* row = new QWidget(cont);
            auto* h = new QHBoxLayout(row);
            h->setContentsMargins(0,0,0,0);
            h->setSpacing(6);
            h->addWidget(lineColorDot);
            btnPickColor = new QToolButton(cont);
            btnPickColor->setText("Color…");
            btnPickColor->setToolTip("Pick color for selected signals.");
            h->addWidget(btnPickColor);
            h->addStretch();
            v->addWidget(makeRow(cont, "Color:", row));
            // Color picking logic
            connect(btnPickColor, &QToolButton::clicked, this, [this]{
                QColor initial = Qt::white;
                QVector<QString> sel;
                if (auto* tree = signalTree_) {
                    if (!tree->selectedItems().isEmpty()) {
                        const QString id = tree->selectedItems().first()->data(0, Qt::UserRole).toString();
                        initial = ui->plotCanvas->signalColor(id);
                    }
                    for (auto* it : tree->selectedItems()) sel.push_back(it->data(0, Qt::UserRole).toString());
                }
                if (sel.isEmpty()) return;
                QColor c = QColorDialog::getColor(initial, this, "Pick Signal Color");
                if (!c.isValid()) return;
                for (const auto& id : sel) ui->plotCanvas->setSignalColor(id, c);
                if (lineColorDot) lineColorDot->setStyleSheet(QString("border-radius:8px; border:1px solid palette(dark); background:%1;").arg(c.name()));
                ui->plotCanvas->requestRepaint();
            });
        }

        // Add groups to main layout
        v->addWidget(lineGroup);
        v->addWidget(scatterGroup);

        // Initially show line settings, hide scatter
        scatterGroup->setVisible(false);

        // Connect plot type changes
        connect(cmbPlotType, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [lineGroup, scatterGroup, this](int index){
            bool isLinePlot = (index == 0);
            lineGroup->setVisible(isLinePlot);
            scatterGroup->setVisible(!isLinePlot);
            
            // Update controls to reflect selected signals' settings in the new mode
            auto* tree = signalTree_;
            if (tree && !tree->selectedItems().isEmpty()) {
                auto* it = tree->selectedItems().first();
                const QString id = it->data(0, Qt::UserRole).toString();
                
                if (isLinePlot) {
                    // Update line controls
                    QVector<qreal> pattern = ui->plotCanvas->signalDashPattern(id);
                    int idx = 0; // Solid (no pattern)
                    if (!pattern.isEmpty()) {
                        if (pattern.size() == 2) {
                            idx = 1; // Dash
                        } else if (pattern.size() == 4 && pattern[2] == pattern[0]) {
                            idx = 2; // Double Dash
                        } else if (pattern.size() == 4 && pattern[2] == 1.0) {
                            idx = 3; // Dash-Dot
                        } else if (pattern.size() == 6 && pattern[2] == 1.0 && pattern[4] == 1.0) {
                            idx = 4; // Dash-Dot-Dot
                        }
                    }
                    if (cmbLineStyle) cmbLineStyle->setCurrentIndex(idx);
                    if (spinLineWidth) spinLineWidth->setValue(ui->plotCanvas->signalWidth(id));
                    if (idx > 0 && !pattern.isEmpty()) {
                        if (spinDashLength) spinDashLength->setValue(pattern[0]);
                        if (spinGapLength) spinGapLength->setValue(pattern[1]);
                    }
                } else {
                    // Update scatter controls
                    if (cmbScatterStyle) cmbScatterStyle->setCurrentIndex(ui->plotCanvas->signalScatterStyle(id));
                    if (spinScatterSize) spinScatterSize->setValue(ui->plotCanvas->signalWidth(id));
                }
            }
            
            // Apply the current UI settings to selected signals
            onStyleChanged();
        });

        connect(cmbLineStyle, &QComboBox::currentIndexChanged, this, &PlottingManager::updateSignalStyleRows);
        updateSignalStyleRows();
        cont->attach(signalStyleSection);
    }

    // Signal Math section (between Signal Style and Plot Appearance)
    signalMathSection = addSection("Signal Math");
    {
        auto* cont = new SettingsPanel(tree, relayout);
        auto* v = new QVBoxLayout(cont);
        v->setContentsMargins(4,4,4,4);
        v->setSpacing(6);
        // Equation reminder
        {
            auto* lblEq = new QLabel("y = a*x + b", cont);
            lblEq->setToolTip("Signal math applies y = a*x + b. Enable 'Invert' to use y = 1/(a*x) + b.");
            v->addWidget(lblEq);
        }
        auto* editGain = new QLineEdit(cont); editGain->setObjectName("mathGain"); editGain->setPlaceholderText("e.g. 180/pi or 1.0"); editGain->setText("1"); editGain->setToolTip("Scale factor a applied to samples before plotting.");
        auto* editOffset = new QLineEdit(cont); editOffset->setObjectName("mathOffset"); editOffset->setPlaceholderText("e.g. 2 or -0.5"); editOffset->setText("0"); editOffset->setToolTip("Offset b added after scaling.");
        auto* chkInvert = new QCheckBox("Invert", cont); chkInvert->setObjectName("mathInvert"); chkInvert->setChecked(false); chkInvert->setToolTip("Use y = 1/(a*x) + b instead of y = a*x + b.");
        auto* chkLegendEq = new QCheckBox("Update legend with equation", cont); chkLegendEq->setObjectName("mathLegendEq"); chkLegendEq->setChecked(false); chkLegendEq->setToolTip("Show the applied equation in the legend instead of the raw signal name.");
        v->addWidget(makeRow(cont, "Gain (a):", editGain));
        v->addWidget(makeRow(cont, "Offset (b):", editOffset));
        v->addWidget(chkInvert);
        v->addWidget(chkLegendEq);
        cont->attach(signalMathSection);
        // Disabled initially until a signal is selected
        auto setEnabledBySel = [this, editGain, editOffset, chkInvert, chkLegendEq](bool en){
            editGain->setEnabled(en); editOffset->setEnabled(en); chkInvert->setEnabled(en); chkLegendEq->setEnabled(en);
        };
        setEnabledBySel(false);
        // Tiny safe expression evaluator for a,b (supports +,-,*,/, parentheses, constants: pi,e)
        auto evalExpr = [](const QString& s, bool& ok) -> double {
            struct P { const QChar* cur; const QChar* end; };
            std::function<double(P&)> parseExpr, parseTerm, parseFactor;
            auto skip = [](P& p){ while (p.cur < p.end && p.cur->isSpace()) ++p.cur; };
            parseFactor = [&](P& p)->double{
                skip(p);
                double sign = 1.0;
                while (p.cur < p.end && (*p.cur == '+' || *p.cur == '-')) { if (*p.cur == '-') sign = -sign; ++p.cur; skip(p);} 
                if (p.cur < p.end && *p.cur == '(') { ++p.cur; double v = parseExpr(p); skip(p); if (p.cur < p.end && *p.cur == ')') ++p.cur; return sign*v; }
                // constants
                if (p.cur+1 <= p.end && (QStringLiteral("pi").startsWith(*p.cur, Qt::CaseInsensitive))) {
                    // match 'pi'
                    if (p.cur+1 < p.end && (p.cur[0] == 'p' || p.cur[0] == 'P') && (p.cur[1] == 'i' || p.cur[1] == 'I')) { p.cur += 2; return sign*M_PI; }
                }
                if (p.cur < p.end && (*p.cur == 'e' || *p.cur == 'E')) { ++p.cur; return sign*M_E; }
                // number
                QString num;
                while (p.cur < p.end && (p.cur->isDigit() || *p.cur == '.' )) { num.append(*p.cur); ++p.cur; }
                bool oknum=false; double v = num.toDouble(&oknum);
                if (!oknum) { ok=false; return 0.0; }
                return sign*v;
            };
            parseTerm = [&](P& p)->double{
                double v = parseFactor(p); for(;;){ skip(p); if (p.cur>=p.end) break; QChar op = *p.cur; if (op!='*' && op!='/') break; ++p.cur; double rhs = parseFactor(p); if (op=='*') v*=rhs; else v/=rhs; }
                return v;
            };
            parseExpr = [&](P& p)->double{
                double v = parseTerm(p); for(;;){ skip(p); if (p.cur>=p.end) break; QChar op = *p.cur; if (op!='+' && op!='-') break; ++p.cur; double rhs = parseTerm(p); if (op=='+') v+=rhs; else v-=rhs; }
                return v;
            };
            P p{ s.constData(), s.constData()+s.size() }; ok = true; double v = parseExpr(p); skip(p); if (p.cur != p.end) ok=false; return v; };
            // Reflect selection into controls and wire changes back to canvas
            auto applyToSelected = [this, editGain, editOffset, chkInvert, chkLegendEq, evalExpr]{
            QVector<QString> sel;
            if (auto* tree = signalTree_) {
                for (auto* it : tree->selectedItems()) sel.push_back(it->data(0, Qt::UserRole).toString());
            }
            if (sel.isEmpty()) return;
            bool okA=false, okB=false;
            double a = evalExpr(editGain->text(), okA);
            double b = evalExpr(editOffset->text(), okB);
            if (!okA && !okB) return; // ignore invalid input
            for (const auto& id : sel) {
                if (okA) ui->plotCanvas->setSignalGain(id, a);
                if (okB) ui->plotCanvas->setSignalOffset(id, b);
                ui->plotCanvas->setSignalInvert(id, chkInvert->isChecked());
                ui->plotCanvas->setSignalLegendEquation(id, chkLegendEq->isChecked());
            }
            ui->plotCanvas->requestRepaint();
        };
        // We'll populate on selection change of the signals tree (connected in refreshSignalList)
        connect(editGain,   &QLineEdit::editingFinished, this, [applyToSelected]{ applyToSelected(); });
        connect(editOffset, &QLineEdit::editingFinished, this, [applyToSelected]{ applyToSelected(); });
        connect(chkInvert,  &QCheckBox::toggled, this, [applyToSelected](bool){ applyToSelected(); });
        connect(chkLegendEq,&QCheckBox::toggled, this, [applyToSelected](bool){ applyToSelected(); });
    }

    // Legend/Grid/Background section
    QTreeWidgetItem* vissec = addSection("Plot Appearance");
    {
        auto* cont = new SettingsPanel(tree, relayout);
        auto* v = new QVBoxLayout(cont);
        v->setContentsMargins(4,4,4,4);
        v->setSpacing(6);
        auto* chkLegend = new QCheckBox("Show legend", cont);
        chkLegend->setChecked(true);
        chkLegend->setToolTip("Toggle legend visibility.");
        auto* chkGrid = new QCheckBox("Show grid", cont);
        chkGrid->setChecked(true);
        chkGrid->setToolTip("Show grid lines aligned to ticks.");
        // Background color row with indicator dot
        auto* btnBg = new QToolButton(cont);
        btnBg->setText("Background…");
        btnBg->setToolTip("Pick plot background color.");
        bgColorDot = new QWidget(cont);
        bgColorDot->setFixedSize(16,16);
        bgColorDot->setStyleSheet("border-radius:8px; border:1px solid palette(dark);");
        auto* bgRow = new QWidget(cont);
        {
            auto* h = new QHBoxLayout(bgRow);
            h->setContentsMargins(0,0,0,0);
            h->setSpacing(6);
            h->addWidget(bgColorDot);
            h->addWidget(btnBg);
            h->addStretch();
        }
        v->addWidget(chkLegend);
        v->addWidget(chkGrid);
        v->addWidget(makeRow(cont, "Canvas:", bgRow));
        cont->attach(vissec);

        connect(chkLegend, &QCheckBox::toggled, ui->plotCanvas, &PlotCanvas::setShowLegend);
        // Also use the same checkbox to control visibility of 3D group name labels
        connect(chkLegend, &QCheckBox::toggled, ui->plotCanvas, &PlotCanvas::setShow3DGroupNames);
        // Ensure initial checkbox state matches the canvas (canvas may have been initialized
        // with a saved/alternative value). Set the checkbox from the canvas so UI reflects
        // the actual drawing state at startup.
        chkLegend->setChecked(ui->plotCanvas->showLegend());
        connect(chkGrid, &QCheckBox::toggled,   ui->plotCanvas, &PlotCanvas::setShowGrid);
        // Sync initial state for the grid checkbox as well
        chkGrid->setChecked(ui->plotCanvas->showGrid());
        connect(btnBg, &QToolButton::clicked, this, [this]{
            QColor c = QColorDialog::getColor(Qt::black, this, "Pick Background Color");
            if (!c.isValid()) return;
            ui->plotCanvas->setBackgroundColor(c);
            if (bgColorDot) bgColorDot->setStyleSheet(QString("border-radius:8px; border:1px solid palette(dark); background:%1;").arg(c.name()));
            // Choose a contrasting grid color automatically (light on dark bg, dark on light bg)
            const int yiq = ((c.red()*299) + (c.green()*587) + (c.blue()*114)) / 1000;
            QColor gridColor = (yiq < 128) ? QColor(220,220,220) : QColor(60,60,60);
            // Use grid toggle to trigger redraw; grid color is handled inside PlotCanvas using palette mid color, so we approximate by switching palette base
            QPalette pal = ui->plotCanvas->palette();
            pal.setColor(QPalette::Mid, gridColor);
            ui->plotCanvas->setPalette(pal);
            ui->plotCanvas->requestRepaint();
        });
        // tick controls moved to X-/Y-Axis sections
    }

    // start collapsed to show only section rows (matching requested look)
    tree->collapseItem(upsec);
    tree->collapseItem(xsec);
    tree->collapseItem(ysec);
    tree->collapseItem(signalStyleSection);
    tree->collapseItem(vissec);


}

void PlottingManager::onPlotModeChanged(int index) {
    const bool is2D = index == 0;
    zAxisSection->setHidden(is2D);
    if (xAxis2DItem) xAxis2DItem->setHidden(!is2D);
    if (xAxis3DItem) xAxis3DItem->setHidden(is2D);
    
    if (yAxis2DItem) yAxis2DItem->setHidden(!is2D);
    if (yAxis3DItem) yAxis3DItem->setHidden(is2D);

    ui->plotCanvas->setPlotMode(is2D ? PlotCanvas::Mode2D : PlotCanvas::Mode3D);
    applyAxes();

    camera3DSection->setHidden(is2D);
    coordinateSection->setHidden(is2D);
    ui->btnAddGroup->setVisible(!is2D);
    ui->groupSearch->setVisible(!is2D);
    ui->tree3DGroups->setVisible(!is2D);
    ui->signalSearch->setVisible(is2D);
    signalTree_->setVisible(is2D);
    groupSignalsSection->setHidden(is2D || selectedGroupIndex_ < 0);
    groupStyleSection->setHidden(is2D || selectedGroupIndex_ < 0);
    if (signalMathSection) signalMathSection->setHidden(!is2D || signalTree_->selectedItems().isEmpty());

    signalStyleSection->setHidden(!is2D || signalTree_->selectedItems().isEmpty());

    overlay_->set3D(!is2D);
    filterBrowser();
    ui->plotCanvas->update();
}

void PlottingManager::editAxisTitle(Qt::Axis axis, QPoint position)
{
    auto *canvas = ui->plotCanvas;
    auto *field = axisLabels_[canvas->plotMode()][axis];
    if (!field) return;

    // Editing on the canvas keeps the sidebar collapsed and uses the same
    // field as a settings edit. The child widget is excluded from exports.
    auto *editor = new QLineEdit(field->text(), canvas);
    editor->setPlaceholderText(tr("%1 Label").arg(QStringLiteral("XYZ").at(axis)));
    const auto size = editor->sizeHint().expandedTo(QSize(200, 0)).boundedTo(canvas->size());
    const int x = qBound(0, position.x() - size.width() / 2, canvas->width() - size.width());
    const int y = qBound(0, position.y() - size.height() / 2, canvas->height() - size.height());
    editor->setGeometry(QRect(QPoint(x, y), size));
    // QLineEdit skips editingFinished on focus loss if the text is unchanged.
    connect(qApp, &QApplication::focusChanged, editor, [editor](QWidget *previous, QWidget *) {
        if (previous == editor) editor->deleteLater();
    });
    connect(editor, &QLineEdit::editingFinished, field, [editor, field] {
        field->setText(editor->text());
        editor->deleteLater();
    });
    new QShortcut(QKeySequence(Qt::Key_Escape), editor, [editor] {
        editor->blockSignals(true);
        editor->deleteLater();
    }, Qt::WidgetShortcut);
    editor->show();
    editor->setFocus();
    editor->selectAll();
}

void PlottingManager::apply2DAxisSettings()
{
    const auto units = cmbTimeUnits->currentIndex();
    const auto title = tr("Time (%1)").arg(units == 0 ? "s" : units == 1 ? "ms" : "ns");
    auto *field = axisLabels_[PlotCanvas::Mode2D][Qt::XAxis];
    if (field->text() == timeTitle_) field->setText(title);
    timeTitle_ = title;
    ui->plotCanvas->setTimeWindowSec(doubleTimeSpan->value());
    ui->plotCanvas->setTimeUnitScale(units == 0 ? 1.0 : units == 1 ? 1e-3 : 1e-9);
    ui->plotCanvas->requestRepaint();
}

void PlottingManager::applyAxes()
{
    const bool is2D = ui->modeTabs->currentIndex() == 0;
    auto *canvas = ui->plotCanvas;
    for (const auto axis : {Qt::XAxis, Qt::YAxis, Qt::ZAxis}) {
        if (auto *field = axisLabels_[canvas->plotMode()][axis])
            canvas->setAxisTitle(axis, field->text());
    }
    const auto &y = is2D ? ySettings2D_ : ySettings3D_;
    canvas->setYAxisLog(y.logScale);
    canvas->setYAxisAutoExpand(y.autoExpand);
    canvas->setYAxisAutoShrink(y.autoShrink);
    canvas->setYAxisRange(y.minVal, y.maxVal);
    if (is2D) {
        apply2DAxisSettings();
    } else {
        canvas->setXAxisLog(xSettings3D_.logScale);
        canvas->setXAxisAutoExpand(xSettings3D_.autoExpand);
        canvas->setXAxisAutoShrink(xSettings3D_.autoShrink);
        canvas->setXAxisRange(xSettings3D_.minVal, xSettings3D_.maxVal);
        canvas->setZAxisLog(zSettings3D_.logScale);
        canvas->setZAxisAutoExpand(zSettings3D_.autoExpand);
        canvas->setZAxisAutoShrink(zSettings3D_.autoShrink);
        canvas->setZAxisRange(zSettings3D_.minVal, zSettings3D_.maxVal);
        canvas->requestRepaint();
    }
}

void PlottingManager::refreshSignalList() {
    const auto defsAll = registry_->listSignals();
    if (!signalTree_) {
        auto* tree = new SignalTree(ui->browser);
        signalTree_ = tree;
        tree->setObjectName("treeSignals");
        tree->setHeaderLabels({tr("Signal"), tr("Show"), tr("Remove")});
        tree->header()->setStretchLastSection(false);
        tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        tree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
        tree->setIndentation(14);
        tree->setUniformRowHeights(true);
        tree->reordered = [this] { updateEnabledSignals(); };
        ui->browserLayout->addWidget(tree, 1);
        connect(tree, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* row, int col) {
            const auto id = row->data(0, Qt::UserRole).toString();
            if (id.isEmpty()) return;
            if (col == 1) updateEnabledSignals();
            if (col == 2 && row->checkState(2) == Qt::Checked)
                QTimer::singleShot(0, this, [this, id] { registry_->untagSignal(id); });
        });
        // Group rows are navigation only.
        connect(tree, &QTreeWidget::itemSelectionChanged, this, [this, tree]{
            const QScopedValueRollback guard(loadingStyle_, true);
            const bool hasSel = ui->modeTabs->currentIndex() == 0 && !tree->selectedItems().isEmpty();
            // Show/hide sections based on selection
            if (signalStyleSection) signalStyleSection->setHidden(!hasSel);
            if (signalMathSection) signalMathSection->setHidden(!hasSel);
            if (cmbLineStyle) cmbLineStyle->setEnabled(hasSel);
            if (spinLineWidth) spinLineWidth->setEnabled(hasSel);
            if (btnPickColor) btnPickColor->setEnabled(hasSel);
            // Also gate Signal Math controls
            if (auto* editGain = ui->treeSettings->findChild<QLineEdit*>("mathGain")) editGain->setEnabled(hasSel);
            if (auto* editOffset = ui->treeSettings->findChild<QLineEdit*>("mathOffset")) editOffset->setEnabled(hasSel);
            if (auto* chkInvert = ui->treeSettings->findChild<QCheckBox*>("mathInvert")) chkInvert->setEnabled(hasSel);
            if (auto* chkLegendEq = ui->treeSettings->findChild<QCheckBox*>("mathLegendEq")) chkLegendEq->setEnabled(hasSel);
            // Reflect first selection's current style into controls
            if (hasSel) {
                auto* it = tree->selectedItems().first();
                const QString id = it->data(0, Qt::UserRole).toString();
                // Update controls to show the selected signal's style
                Qt::PenStyle st = ui->plotCanvas->signalStyle(id);
                
                // Determine plot type based on signal style
                bool isScatter = (st == Qt::DotLine);
                if (cmbPlotType) cmbPlotType->setCurrentIndex(isScatter ? 1 : 0);
                
                if (isScatter) {
                    // Update scatter controls
                    if (cmbScatterStyle) cmbScatterStyle->setCurrentIndex(ui->plotCanvas->signalScatterStyle(id));
                    if (spinScatterSize) spinScatterSize->setValue(ui->plotCanvas->signalWidth(id));
                } else {
                    // Update line controls based on dash pattern
                    QVector<qreal> pattern = ui->plotCanvas->signalDashPattern(id);
                    int idx = 0; // Solid (no pattern)
                    if (!pattern.isEmpty()) {
                        if (pattern.size() == 2) {
                            idx = 1; // Dash
                        } else if (pattern.size() == 4 && pattern[2] == pattern[0]) {
                            idx = 2; // Double Dash
                        } else if (pattern.size() == 4 && pattern[2] == 1.0) {
                            idx = 3; // Dash-Dot
                        } else if (pattern.size() == 6 && pattern[2] == 1.0 && pattern[4] == 1.0) {
                            idx = 4; // Dash-Dot-Dot
                        }
                    }
                    if (cmbLineStyle) cmbLineStyle->setCurrentIndex(idx);
                    if (spinLineWidth) spinLineWidth->setValue(ui->plotCanvas->signalWidth(id));
                    // Update dash controls if not solid
                    if (idx > 0 && !pattern.isEmpty()) {
                        if (spinDashLength) spinDashLength->setValue(pattern[0]);
                        if (spinGapLength) spinGapLength->setValue(pattern[1]);
                    }
                    
                    updateSignalStyleRows();
                }
                
                // Update color dot to match selected signal
                if (lineColorDot) {
                    const QColor col = ui->plotCanvas->signalColor(id);
                    lineColorDot->setStyleSheet(QString("border-radius:8px; border:1px solid palette(dark); background:%1;").arg(col.name()));
                }
                // Reflect per-signal math
                if (auto* editGain = ui->treeSettings->findChild<QLineEdit*>("mathGain")) {
                    editGain->blockSignals(true); editGain->setText(QString::number(ui->plotCanvas->signalGain(id), 'g', 6)); editGain->blockSignals(false);
                }
                if (auto* editOffset = ui->treeSettings->findChild<QLineEdit*>("mathOffset")) {
                    editOffset->blockSignals(true); editOffset->setText(QString::number(ui->plotCanvas->signalOffset(id), 'g', 6)); editOffset->blockSignals(false);
                }
                if (auto* chkInvert = ui->treeSettings->findChild<QCheckBox*>("mathInvert")) {
                    chkInvert->blockSignals(true); chkInvert->setChecked(ui->plotCanvas->signalInvert(id)); chkInvert->blockSignals(false);
                }
                if (auto* chkLegendEq = ui->treeSettings->findChild<QCheckBox*>("mathLegendEq")) {
                    chkLegendEq->blockSignals(true); chkLegendEq->setChecked(ui->plotCanvas->signalLegendEquation(id)); chkLegendEq->blockSignals(false);
                }
            } else {
                // No selection: clear/neutral color dot
                if (lineColorDot) lineColorDot->setStyleSheet("border-radius:8px; border:1px solid palette(dark);");
            }
        });
        // Initially hide sections and disable style controls
        if (signalStyleSection) signalStyleSection->setHidden(true);
        if (signalMathSection) signalMathSection->setHidden(true);
        if (cmbLineStyle) cmbLineStyle->setEnabled(false);
        if (spinLineWidth) spinLineWidth->setEnabled(false);
        if (btnPickColor) btnPickColor->setEnabled(false);
    }

    // Update in place so tagging or renaming another field preserves selection,
    // collapsed branches, sibling order and the enabled fields.
    QHash<QString, QTreeWidgetItem*> branches, leaves;
    for (QTreeWidgetItemIterator it(signalTree_); *it; ++it) {
        const auto key = (*it)->data(0, BranchKey).toString();
        if (key.isEmpty()) leaves.insert((*it)->data(0, Qt::UserRole).toString(), *it);
        else branches.insert(key, *it);
    }
    for (const auto& def : defsAll) {
        const auto titles = signalPath(def);
        auto* parent = signalParent(signalTree_->invisibleRootItem(), branches, def.id, titles);
        auto* leaf = leaves.take(def.id);
        if (!leaf) {
            leaf = new QTreeWidgetItem(parent);
            leaf->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            leaf->setCheckState(1, Qt::Unchecked);
            leaf->setCheckState(2, Qt::Unchecked);
            leaf->setToolTip(2, tr("Remove this signal from the registry"));
            leaf->setData(0, Qt::UserRole, def.id);
        }
        leaf->setText(0, titles.last());
        leaf->setToolTip(0, def.displayLabel() + "\n" + def.id);
    }
    for (auto* leaf : leaves) {
        auto* parent = leaf->parent();
        delete leaf;
        while (parent && parent->childCount() == 0) {
            auto* next = parent->parent();
            delete parent;
            parent = next;
        }
    }
    updateEnabledSignals();
    refreshGroupBindings(defsAll);
    loadGroupSignals(defsAll);
    filterBrowser();
}

void PlottingManager::updateEnabledSignals() {
    enabledOrdered_.clear();
    for (QTreeWidgetItemIterator it(signalTree_); *it; ++it) {
        if ((*it)->checkState(1) == Qt::Checked)
            enabledOrdered_.append((*it)->data(0, Qt::UserRole).toString());
    }
    ui->plotCanvas->setEnabledSignals(enabledOrdered_);
}

void PlottingManager::onStyleChanged() {
    if (loadingStyle_) return;
    // Apply style to selected signals (from tree)
    QVector<QString> sel;
    if (auto* tree = signalTree_) {
        for (auto* it : tree->selectedItems()) sel.push_back(it->data(0, Qt::UserRole).toString());
    }
    // If nothing is explicitly selected, apply to all currently enabled (visible) signals so controls always have an effect
    if (sel.isEmpty()) {
        sel = enabledOrdered_;
    }

    if (!cmbLineStyle || !spinLineWidth || !spinDashLength || !spinGapLength ||
        !cmbScatterStyle || !spinScatterSize) return;

    for (const auto& id : sel) {
        // Check plot type from combo box
        bool isScatterMode = (cmbPlotType->currentIndex() == 1);

        if (isScatterMode) {
            // Scatter plot - use custom style for point drawing
            ui->plotCanvas->setSignalStyle(id, Qt::DotLine); // Special marker for scatter
            ui->plotCanvas->setSignalWidth(id, spinScatterSize->value());
            ui->plotCanvas->setSignalScatterStyle(id, cmbScatterStyle->currentIndex());
        } else {
            // Line plot - create custom dash patterns
            Qt::PenStyle style = Qt::SolidLine;
            QVector<qreal> dashPattern;

            const QString st = cmbLineStyle->currentText();
            int dashLen = spinDashLength->value();
            int gapLen = spinGapLength->value();

            if (st == "Solid") {
                style = Qt::SolidLine;
                ui->plotCanvas->setSignalDashPattern(id, QVector<qreal>()); // Clear dash pattern
            } else if (st == "Dash") {
                style = Qt::CustomDashLine;
                dashPattern = {qreal(dashLen), qreal(gapLen)};
            } else if (st == "Double Dash") {
                style = Qt::CustomDashLine;
                dashPattern = {qreal(dashLen), qreal(gapLen), qreal(dashLen), qreal(gapLen)};
            } else if (st == "Dash-Dot") {
                style = Qt::CustomDashLine;
                dashPattern = {qreal(dashLen), qreal(gapLen), 1.0, qreal(gapLen)};
            } else if (st == "Dash-Dot-Dot") {
                style = Qt::CustomDashLine;
                dashPattern = {qreal(dashLen), qreal(gapLen), 1.0, qreal(gapLen), 1.0, qreal(gapLen)};
            }

            ui->plotCanvas->setSignalWidth(id, spinLineWidth->value());
            ui->plotCanvas->setSignalStyle(id, style);
            if (!dashPattern.isEmpty()) {
                ui->plotCanvas->setSignalDashPattern(id, dashPattern);
            }
        }
    }
    ui->plotCanvas->requestRepaint();
}

void PlottingManager::updateSignalStyleRows()
{
    const bool dashed = cmbLineStyle->currentIndex() > 0;
    dashLengthRow->setVisible(dashed);
    gapLengthRow->setVisible(dashed);
}

void PlottingManager::updateGroupStyleRows()
{
    const auto head = cmbHeadPointStyle->currentText();
    const bool marker = head != "Axes" && head != "None";
    headColorRow->setVisible(marker);
    headPointSizeRow->setVisible(marker);

    const bool tail = chkTailEnable->isChecked();
    const bool points = tail && cmbTailPointStyle->currentText() != "None";
    const auto line = cmbTailLineStyle->currentText();
    const bool lines = tail && line != "None";
    tailTimeSpanRow->setVisible(tail);
    tailPointStyleRow->setVisible(tail);
    tailPointColorRow->setVisible(points);
    tailPointSizeRow->setVisible(points);
    tailLineStyleRow->setVisible(tail);
    tailLineColorRow->setVisible(lines);
    tailLineWidthRow->setVisible(lines);
    tailDashLengthRow->setVisible(lines && line.contains("Dash"));
    tailGapLengthRow->setVisible(lines && line.contains("Dash"));
}

void PlottingManager::refreshGroupBindings(const QVector<PlotSignalDef>& definitions) {
    auto* tree = ui->tree3DGroups;
    if (!tree->topLevelItemCount()) {
        bindingLabels_.clear();
        return;
    }
    const QSignalBlocker blocker(tree);
    QHash<QString, QString> tagged;
    for (const auto& def : definitions) tagged.insert(def.id, def.label);

    // Retain the last readable labels only while a group still references them.
    QHash<QString, QString> labels;
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        auto* root = tree->topLevelItem(i);
        const auto& group = groups3D_.at(i);
        QHash<QString, QTreeWidgetItem*> branches, fields;
        for (QTreeWidgetItemIterator it(root); *it; ++it) {
            auto* node = *it;
            if (node == root) continue;
            if (!node->parent()) break;
            const auto key = node->data(0, BranchKey).toString();
            if (!key.isEmpty()) branches.insert(key, node);
            else fields.insert(node->data(0, Qt::UserRole + 2).toString(), node);
        }

        QStringList removed;
        auto bind = [&](const QString& axis, const QString& id) {
            if (id.isEmpty()) return;
            const auto def = tagged.constFind(id);
            const bool missing = def == tagged.cend();
            const QString label = missing || def->isEmpty() ? bindingLabels_.value(id) : *def;
            labels.insert(id, label);
            const auto titles = signalPath({id, label});
            auto* parent = signalParent(root, branches, id, titles, i);
            auto* field = fields.value(axis);
            if (!field) {
                field = new QTreeWidgetItem(parent);
                field->setData(0, Qt::UserRole, i);
                field->setData(0, Qt::UserRole + 2, axis);
                field->setFlags(Qt::ItemIsEnabled);
            }
            if (missing) removed.append(axis);
            const auto text = axis + " → " + titles.last();
            field->setText(0, missing ? tr("%1 (removed)").arg(text) : text);
            field->setToolTip(0, missing ? tr("Tag this field again to restore the binding.\n%1").arg(id) : id);
        };
        const QStringList axes{"X", "Y", "Z"};
        for (int j = 0; j < qMin(3, int(group.signalIds.size())); ++j)
            bind(axes[j], group.signalIds[j]);
        if (group.attitudeMode == "Euler") {
            bind("Roll", group.rollSignal);
            bind("Pitch", group.pitchSignal);
            bind("Yaw", group.yawSignal);
        } else if (group.attitudeMode == "Quaternion") {
            bind("qx", group.qxSignal);
            bind("qy", group.qySignal);
            bind("qz", group.qzSignal);
            bind("qw", group.qwSignal);
        }
        root->setToolTip(0, removed.isEmpty() ? group.name : tr("%1 (%2 removed)").arg(group.name, removed.join(", ")));
    }
    bindingLabels_.swap(labels);
}

// Populate or refresh the 3D groups tree from the groups3D_ model
void PlottingManager::updateGroups3DList() {
    auto *tree = ui->tree3DGroups;

    // Rebuilding clears the selection and can change every group index.
    selectedGroupIndex_ = -1;
    groupSignalsSection->setHidden(true);
    groupStyleSection->setHidden(true);
    const QSignalBlocker block(tree);

    tree->clear();
    for (int i = 0; i < groups3D_.size(); ++i) {
        const auto& g = groups3D_.at(i);
        auto* it = new QTreeWidgetItem(tree);
        it->setText(0, g.name);
        it->setData(0, Qt::UserRole, i);
        it->setFlags(it->flags() | Qt::ItemIsEditable | Qt::ItemIsUserCheckable);
        it->setCheckState(1, g.enabled ? Qt::Checked : Qt::Unchecked);

        auto* chkDel = new QCheckBox(tree);
        chkDel->setToolTip("Delete this 3D group");
        tree->setItemWidget(it, 2, chkDel);
        connect(chkDel, &QCheckBox::toggled, this, [this, i, tree](bool on){
            if (!on) return; // act only when checked
            if (i < 0 || i >= groups3D_.size()) return;
            const int next = selectedGroupIndex_ - (selectedGroupIndex_ > i ? 1 : 0);
            groups3D_.removeAt(i);
            updateGroups3DList();
            ui->plotCanvas->setGroups3D(groups3D_);
            if (!groups3D_.isEmpty())
                tree->setCurrentItem(tree->topLevelItem(qBound(0, next, int(groups3D_.size()) - 1)));
        });
    }

    refreshGroupBindings(registry_->listSignals());
    filterBrowser();
}
