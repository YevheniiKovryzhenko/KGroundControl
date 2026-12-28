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

#include "mavlink_communication/source_selection.h"
#include "hardware_io/joystick_manager.h"
#include "ui_joystick_manager.h"
#include <QMenu>
#include "general/widget_helpers.h"
#include "plot/plot_signal_registry.h"
#include "plot/plot_signal_ui_helpers.h"

#include <QSettings>
#include <QHeaderView>
#include <QTimer>
#include <QScopedValueRollback>
#include <QSet>
#include <QSignalBlocker>
#include <QPainter>
#include <QLineEdit>
#include <QGridLayout>
#include <QComboBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QInputDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QSpinBox>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QFileDialog>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonParseError>
#include <QDateTime>
#include <QToolButton>
#include <QFrame>
#include <QMouseEvent>
#include <QPalette>
#include <QApplication>

CollapsibleGroup::CollapsibleGroup(QWidget* parent)
    : QWidget(parent)
{
    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    mainLayout->setSpacing(0);            // header and content share the same border — no gap
    mainLayout->setContentsMargins(3, 3, 3, 3);  // inset from the painted outer border

    // ---- Header band -------------------------------------------------------
    // One styled QFrame acts as the entire clickable header band.
    // Styled to look like an unpressed button using palette(button) background.
    headerFrame_ = new QFrame(this);
    headerFrame_->setFrameShape(QFrame::NoFrame);
    headerFrame_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    headerFrame_->setCursor(Qt::PointingHandCursor);
    headerFrame_->installEventFilter(this);
    headerFrame_->setObjectName("cgHeader");
    // Button-like appearance: palette button color, rounded top corners.
    // Using palette() refs so it adapts to the active Qt style/theme.
    headerFrame_->setStyleSheet(
        "QFrame#cgHeader {"
        "  background-color: palette(button);"
        "  border-radius: 3px;"
        "  padding: 1px;"
        "}");

    headerLayout_ = new QHBoxLayout(headerFrame_);
    headerLayout_->setContentsMargins(4, 2, 4, 2);
    headerLayout_->setSpacing(6);

    // Arrow indicator — mouse-transparent so clicks reach the frame
    arrowButton_ = new QToolButton(headerFrame_);
    arrowButton_->setArrowType(Qt::RightArrow);
    arrowButton_->setAutoRaise(true);
    arrowButton_->setFixedSize(20, 20);
    arrowButton_->setAttribute(Qt::WA_TransparentForMouseEvents);
    headerLayout_->addWidget(arrowButton_);

    // Title
    titleLabel_ = new QLabel(headerFrame_);
    QFont f = QApplication::font();
    f.setBold(true);
    titleLabel_->setFont(f);
    titleLabel_->setAttribute(Qt::WA_TransparentForMouseEvents);
    headerLayout_->addWidget(titleLabel_);

    // ---- Content widget (hidden by default) --------------------------------
    contentWidget_ = new QWidget(this);
    contentWidget_->setVisible(false);
    contentWidget_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    contentWidget_->setContentsMargins(10, 5, 10, 5);
    // Slightly different background tone to distinguish content from header/surroundings.
    contentWidget_->setAutoFillBackground(true);
    applyContentPalette();

    mainLayout->addWidget(headerFrame_);
    mainLayout->addWidget(contentWidget_);

    updateArrow();
}

bool CollapsibleGroup::eventFilter(QObject* obj, QEvent* ev)
{
    if (obj == headerFrame_ && ev->type() == QEvent::MouseButtonPress) {
        if (static_cast<QMouseEvent*>(ev)->button() == Qt::LeftButton) {
            toggle();
            return true;
        }
    }
    return QWidget::eventFilter(obj, ev);
}

// Draw a rounded border around the entire group (encloses header + content).
void CollapsibleGroup::paintEvent(QPaintEvent* e)
{
    QWidget::paintEvent(e);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QPen pen(palette().color(QPalette::Shadow), 1);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
}

void CollapsibleGroup::setTitle(const QString& title)
{
    if (titleLabel_)
        titleLabel_->setText(title);
}

void CollapsibleGroup::setContentLayout(QLayout* layout)
{
    if (contentWidget_ && layout) {
        // Remove old layout if exists
        if (contentWidget_->layout()) {
            delete contentWidget_->layout();
        }
        contentWidget_->setLayout(layout);
    }
}

void CollapsibleGroup::setCollapsed(bool collapsed)
{
    collapsed_ = collapsed;
    contentWidget_->setVisible(!collapsed_);
    updateArrow();
    emit collapsedChanged(collapsed_);
}

void CollapsibleGroup::toggle()
{
    setCollapsed(!collapsed_);
}

void CollapsibleGroup::updateArrow()
{
    if (arrowButton_)
        arrowButton_->setArrowType(collapsed_ ? Qt::RightArrow : Qt::DownArrow);
}

void CollapsibleGroup::applyContentPalette()
{
    if (!contentWidget_) return;
    QPalette pal = palette();
    QColor bg = pal.color(QPalette::Window);
    pal.setColor(QPalette::Window, bg.darker(112));
    contentWidget_->setPalette(pal);
}

void CollapsibleGroup::changeEvent(QEvent* ev)
{
    QWidget::changeEvent(ev);
    if (ev->type() == QEvent::PaletteChange)
        applyContentPalette();
}

/*
 * Joystick_manager widget and helpers
 * -----------------------------------
 * Provides a convenient UI for user calibration and role assignment of
 * joystick axes, buttons, and POV hats.  The configuration is stored per
 * hardware ID using QSettings (via QJoysticks) and is automatically saved
 * whenever the user makes a change.  Mapping roles are kept unique across
 * all connected joysticks – any assignment will clear duplicates on other
 * devices immediately.
 *
 * The file also defines small support widgets (JoystickAxisBar, JoystickButton,
 * POVIndicator) used by the manager to display real‑time input values and
 * calibration data.
 */

// ---- POV indicator widget --------------------------------------------------
POVIndicator::POVIndicator(QWidget *parent, int joystick, int pov_idx)
    : QWidget(parent), joystickId(joystick), povIndex(pov_idx)
{
    setFixedSize(38, 38);
    // listen for changes from background manager (not directly from QJoysticks)
    if (auto *mgr = remote_control::global_manager()) {
        connect(mgr, &remote_control::manager::rawPovValueUpdated, this,
                [this](int joy, int p, qreal ang){
                    if (joy == joystickId && p == povIndex) {
                        setAngle(static_cast<int>(ang));
                    }
                });
    }
    // initialize current angle from SharedRawValues
    qreal a = remote_control::sharedRawValues().getPovValue(joystickId, povIndex);
    if (a >= 0) setAngle(static_cast<int>(a));  // leave at -1 otherwise
}

void POVIndicator::setAngle(int a)
{
    if (angle != a) {
        angle = a;
        update();
    }
}

void POVIndicator::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QRect r = rect().adjusted(5,5,-5,-5);
    p.setPen(palette().text().color());
    p.drawEllipse(r);
    if (angle >= 0) {
        qreal rad = qDegreesToRadians((qreal)angle - 90.0);
        QPointF center = r.center();
        qreal len = r.width()/2.0;
        QPointF tip(center.x() + len*qCos(rad), center.y() + len*qSin(rad));
        QPolygonF arrow;
        arrow << center;
        arrow << tip;
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::red);
        p.drawEllipse(tip, 4,4);
        p.setPen(QPen(Qt::red,2));
        p.drawLine(center, tip);
    }
}

Joystick_manager::Joystick_manager(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::Joystick_manager)
{
    ui->setupUi(this);

    setWindowFlags(Qt::Window);
    setWindowIcon(QIcon(":/resources/Images/Logo/KGC_Logo.png"));
    for (auto *splitter : {ui->configurationSplitter, ui->remoteSplitter, ui->outputSplitter})
        splitter->setChildrenCollapsible(false);
    ui->configurationSplitter->setSizes({235, 440, 410});
    ui->remoteSplitter->setSizes({255, 835});
    ui->outputSplitter->setSizes({300, 530});
    ui->inputDetails->hide();
    ui->outputDetails->hide();
    ui->button_remove->setEnabled(false);

    ui->devices->setSpacing(2);
    ui->devices->setStyleSheet(
        "QListWidget::item { padding: 11px 8px; background: palette(button); color: palette(button-text); }"
        "QListWidget::item:hover:!selected { background: palette(midlight); }"
        "QListWidget::item:selected { background: palette(highlight); color: palette(highlighted-text); }");
    connect(ui->devices, &QListWidget::currentRowChanged, this, &Joystick_manager::selectDevice);

    ui->inputs->setExpandsOnDoubleClick(false);
    ui->inputs->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    ui->inputs->setStyleSheet(
        "QTreeWidget::item { padding: 0px 6px; }"
        "QTreeWidget::item:hover:!selected { background: palette(midlight); }"
        "QTreeWidget::item:selected { background: palette(highlight); color: palette(highlighted-text); }");
    connect(ui->inputs, &QTreeWidget::itemClicked, this, [](QTreeWidgetItem *item) {
        if (!item->parent()) item->setExpanded(!item->isExpanded());
    });
    connect(ui->inputs, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
        const bool selected = item && item->parent();
        if (selected) ui->inputPages->setCurrentIndex(item->data(0, Qt::UserRole).toInt());
        ui->inputDetails->setVisible(selected);
    });

    ui->roles->setBackgroundRole(QPalette::Base);
    ui->roles->setAutoFillBackground(true);
    widget_helpers::installConnectionRows(ui->outputs);
    ui->outputs->setSpacing(2);
    connect(ui->outputs, &QListWidget::currentRowChanged, this, &Joystick_manager::selectOutput);
    connect(ui->outputs, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
        toggleOutput(ui->outputs->row(item), item->checkState() == Qt::Checked);
    });
    connect(ui->outputs, &QListWidget::itemDoubleClicked, this, &Joystick_manager::renameOutput);
    ui->outputs->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(ui->outputs, &QListWidget::customContextMenuRequested, this, [this](QPoint pos) {
        auto *item = ui->outputs->itemAt(pos);
        if (!item) return;
        ui->outputs->setCurrentItem(item);
        QMenu menu(this);
        menu.addAction(tr("Rename"), this, &Joystick_manager::renameOutput);
        menu.exec(ui->outputs->viewport()->mapToGlobal(pos));
    });

    if (remote_control::global_manager()) {
        connect(remote_control::global_manager(), &remote_control::manager::relaysReady,
                this, &Joystick_manager::update_joystick_list, Qt::QueuedConnection);
        connect(remote_control::global_manager(), &remote_control::manager::roleAssignmentsChanged,
                this, &Joystick_manager::on_role_assignments_changed, Qt::QueuedConnection);
        auto *display = new QTimer(this);
        connect(display, &QTimer::timeout, this, [this] {
            if (!isVisible()) return;
            if (ui->tabs->currentWidget() == ui->configuration) {
                for (auto *bar : std::as_const(axisBars_)) {
                    const auto raw = remote_control::sharedRawValues().getAxisValue(bar->joystickId, bar->axisId);
                    bar->setValue(qRound(1500 + 500 * raw));
                }
                return;
            }
            const auto roles = remote_control::sharedRoleValues().getAllValues();
            for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
                update_role_value(it.key(), it.value());
            }
            for (const auto &field : std::as_const(fieldWidgets)) {
                if (!field.valueLabel) continue;
                const auto text = roles.contains(field.role) ? QString::number(roles.value(field.role)) : tr("—");
                if (field.valueLabel->text() != text) field.valueLabel->setText(text);
            }
        });
        display->start(33);

        // Backend relay state changes → refresh the corresponding enable checkbox
        connect(remote_control::global_manager(), &remote_control::manager::relayStateChanged,
            this, [this](int idx, bool /*connectable*/, bool /*userEnabled*/){
                refresh_output_connectivity(idx);
            }, Qt::QueuedConnection);
            
        // Backend command state changes → refresh the corresponding enable checkbox
        connect(remote_control::global_manager(), &remote_control::manager::commandStateChanged,
            this, [this](int cmdIdx, bool /*connectable*/){
                auto *gm = remote_control::global_manager();
                if (!gm) return;
                // Find the output index for this command in the unified list
                int cmdCount = 0;
                for (int i = 0; i < m_outputList.size(); ++i) {
                    if (m_outputList[i].isCommand) {
                        if (cmdCount == cmdIdx) {
                            refresh_output_connectivity(i);
                            break;
                        }
                        cmdCount++;
                    }
                }
            }, Qt::QueuedConnection);

        connect(remote_control::global_manager(), &remote_control::manager::targetsChanged,
                this, &Joystick_manager::refreshTargetSelectors);

        // Count changes (add/remove) → full list rebuild
        connect(remote_control::global_manager(), &remote_control::manager::relayCountChanged,
            this, &Joystick_manager::update_outputs_list, Qt::QueuedConnection);
        connect(remote_control::global_manager(), &remote_control::manager::commandCountChanged,
            this, &Joystick_manager::update_outputs_list, Qt::QueuedConnection);
        connect(remote_control::global_manager(), &remote_control::manager::relaysReady,
            this, &Joystick_manager::update_outputs_list, Qt::QueuedConnection);
    }
    connect(&PlotSignalRegistry::instance(), &PlotSignalRegistry::signalsChanged,
            this, &Joystick_manager::syncRelayPlotCheckboxes, Qt::QueuedConnection);

    joysticks = QJoysticks::getInstance();
    update_joystick_list();
    connect(joysticks, &QJoysticks::countChanged, this, &Joystick_manager::update_joystick_list);
    connect(ui->pushButton_reset, &QPushButton::clicked, this, &Joystick_manager::on_pushButton_reset_clicked);
    connect(ui->pushButton_export, &QPushButton::clicked, this, &Joystick_manager::on_pushButton_export_clicked);
    connect(ui->pushButton_import, &QPushButton::clicked, this, &Joystick_manager::on_pushButton_import_clicked);
    update_roles_list();
    update_outputs_list();

    connect(ui->pushButton_cal_axes, &QPushButton::toggled,
            this, &Joystick_manager::on_pushButton_cal_axes_toggled);
}

void Joystick_manager::prepareForShutdown()
{
    ui->pushButton_cal_axes->setChecked(false);
    // Save calibration/roles while the remote_control::manager (which owns the
    // axis/button/pov managers) is still alive.  Then null out every raw pointer
    // held by the child widgets so that the later destructor call to
    // commitRolesToDevice() hits only null-guarded branches and does nothing.
    // Persist relay config via backend before the port list is torn down.
    if (auto *gm = remote_control::global_manager()) gm->saveRelays();
    commitRolesToDevice();

    for (auto *bar : std::as_const(axisBars_)) bar->joystick = nullptr;
    for (auto *b : ui->inputPages->findChildren<JoystickButton *>()) b->button = nullptr;
    for (auto *ind : std::as_const(povIndicators_)) ind->pov = nullptr;
}

Joystick_manager::~Joystick_manager()
{
    ui->pushButton_cal_axes->setChecked(false);
    // persist current joystick settings on exit — go through commitRolesToDevice
    // so that any UI-side output settings not yet flushed are included
    commitRolesToDevice();
    // Relay threads are owned and managed exclusively by remote_control::manager;
    // nothing to clean up here.
    delete ui;
}

void Joystick_manager::attachManagerToPov(POVIndicator *ind)
{
    if (!ind || ind->pov) return; // already attached or invalid
    remote_control::manager *bg = remote_control::global_manager();
    if (!bg) return;
    auto *m = bg->ensurePovManager(ind->joystickId, ind->povIndex);
    if (!m) return;
    ind->pov = m;
    m->fetch_update();
}

void Joystick_manager::update_joystick_list()
{
    // SDL may reorder identical devices on hot-plug. Keep the instance, never
    // commit the old controls to a device that inherited its position.
    const QSignalBlocker blocker(ui->devices);
    const auto previous = ui->devices->currentItem()
        ? ui->devices->currentItem()->data(Qt::UserRole).toInt() : -1;
    ui->devices->clear();
    current_joystick_id = -1;
    int selected = 0;
    const auto names = joysticks->deviceNames();
    for (int i = 0; i < names.size(); ++i) {
        auto *device = joysticks->getInputDevice(i);
        auto *item = new QListWidgetItem(names[i], ui->devices);
        item->setToolTip(names[i]);
        item->setTextAlignment(Qt::AlignCenter);
        item->setData(Qt::UserRole, device->instanceID);
        if (device->instanceID == previous) selected = i;
    }
    if (names.isEmpty()) {
        auto *empty = new QListWidgetItem(tr("No joystick connected"), ui->devices);
        empty->setFlags(Qt::NoItemFlags);
        selected = -1;
    }
    ui->devices->setCurrentRow(selected);
    selectDevice(selected);
}

QTreeWidgetItem *Joystick_manager::addInputGroup(const QString &name, int count)
{
    auto *group = new QTreeWidgetItem(ui->inputs, {tr("%1 (%2)").arg(name).arg(count)});
    group->setFirstColumnSpanned(true);
    group->setSizeHint(0, QSize(1, fontMetrics().height() + 16));
    group->setBackground(0, palette().button());
    group->setForeground(0, palette().buttonText());
    group->setExpanded(true);
    return group;
}

void Joystick_manager::addInput(QTreeWidgetItem *group, const QString &name, QWidget *indicator, QWidget *page)
{
    auto *item = new QTreeWidgetItem(group, {name});
    item->setSizeHint(1, QSize(1, qMax(fontMetrics().height() + 14, indicator->minimumHeight() + 8)));
    item->setData(0, Qt::UserRole, ui->inputPages->addWidget(page));
    auto *cell = new QWidget;
    cell->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto *layout = new QHBoxLayout(cell);
    layout->setContentsMargins(4, 3, 10, 3);
    layout->addWidget(indicator, 1, qobject_cast<QProgressBar *>(indicator) ? Qt::AlignVCenter : Qt::AlignRight | Qt::AlignVCenter);
    ui->inputs->setItemWidget(item, 1, cell);
}

// When a role is assigned on one joystick, ensure no other device has the
// same mapping.  The caller should pass an index > 0 (0 is UNUSED).
void Joystick_manager::clearRoleFromOtherDevices(int role)
{
    if (role <= 0 || !joysticks) return;

    for (int j = 0; j < joysticks->count(); ++j)
    {
        if (j == current_joystick_id) continue;
        QJoystickDevice *d = joysticks->getInputDevice(j);
        if (!d) continue;
        bool changed = false;
        for (int a = 0; a < d->axisCalibration.count(); ++a)
        {
            if (d->axisCalibration[a].mapped_role == role)
            {
                d->axisCalibration[a].mapped_role = -1;
                changed = true;
            }
        }
        for (int b = 0; b < d->buttonRole.count(); ++b)
        {
            if (d->buttonRole[b] == role)
            {
                d->buttonRole[b] = -1;
                changed = true;
            }
        }
        for (int p = 0; p < d->povRole.count(); ++p)
        {
            if (d->povRole[p] == role)
            {
                d->povRole[p] = -1;
                changed = true;
            }
        }
        if (changed) {
            if (auto *manager = remote_control::global_manager())
                manager->applyDeviceCalibration(d->hardwareId);
            joysticks->saveCalibration(d->hardwareId);
        }
    }
}

static void populateRoleSelector(QComboBox *box)
{
    const auto roles = QMetaEnum::fromType<remote_control::channel::enums::role>();
    for (int i = 0; i < roles.keyCount(); ++i)
        box->addItem(QString::fromLatin1(roles.key(i)), roles.value(i));
}

// The three input types share a stack with unrelated mode selectors. Bind
// each role selector directly to its channel so only its owner can reset it.
template<class Channel>
void Joystick_manager::bindRole(QComboBox *box, Channel *channel)
{
    populateRoleSelector(box);
    box->installEventFilter(this);
    box->setEnabled(channel != nullptr);
    if (!channel) return;

    auto display = [box](int role) {
        const QSignalBlocker blocker(box);
        box->setCurrentIndex(qMax(0, box->findData(role)));
    };
    display(channel->role());
    connect(channel, &Channel::role_updated, box, display);
    connect(box, &QComboBox::currentIndexChanged, box, [this, box, channel](int index) {
        if (index < 0) return;
        const int role = box->itemData(index).toInt();
        auto *manager = remote_control::global_manager();
        if (!manager || role == channel->role()) return;
        if (role > 0) {
            for (auto *axis : manager->axisManagers()) axis->unset_role(role);
            for (auto *button : manager->buttonManagers()) button->unset_role(role);
            for (auto *pov : manager->povManagers()) pov->unset_role(role);
            clearRoleFromOtherDevices(role);
        }
        channel->set_role(role);
        commitRolesToDevice();
        update_roles_list();
    });
}

void Joystick_manager::add_axis(QTreeWidgetItem *group, int axis_id)
{
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setSpacing(10);
    remote_control::manager *bg_mgr = remote_control::global_manager();
    remote_control::channel::axis::joystick::manager *axis_mgr = nullptr;
    int jsid = -1; // SDL id of selected joystick
    if (bg_mgr) {
        if (joysticks && joysticks->joystickExists(current_joystick_id)) {
            jsid = joysticks->getInputDevice(current_joystick_id)->id;
        }
        if (jsid >= 0) {
            const auto &managers = bg_mgr->axisManagers();
            for (auto *m : managers) {
                if (m && m->joystick_id() == jsid && m->axis_id() == axis_id) {
                    axis_mgr = m;
                    break;
                }
            }
        }
    }

    // Always ensure a manager exists for this axis – managers are the sole
    // QJoysticks subscribers; the UI never touches SDL directly.
    if (jsid >= 0) {
        if (auto *bg = remote_control::global_manager()) {
            if (!axis_mgr)
                axis_mgr = bg->ensureAxisManager(jsid, axis_id);
        }
    }
    JoystickAxisBar* axis_slider_ = new JoystickAxisBar(page, axis_mgr, jsid, axis_id);
    QFontMetrics font_metrics(axis_slider_->font());
    axis_slider_->setMinimumHeight(font_metrics.height());
    axis_slider_->setMaximumHeight(font_metrics.height());
    axis_slider_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    axisBars_.append(axis_slider_);
    addInput(group, tr("Axis %1").arg(axis_id), axis_slider_, page);
    if (axis_slider_->joystick) {
        connect(this, &Joystick_manager::calibration_mode_toggled, axis_slider_->joystick, &remote_control::channel::axis::joystick::manager::set_calibration_mode, Qt::UniqueConnection);
        connect(this, &Joystick_manager::reset_calibration, axis_slider_->joystick, &remote_control::channel::axis::joystick::manager::reset_calibration, Qt::UniqueConnection);
        // inform axis manager of current calibration state; slider has no role
        if (ui && ui->pushButton_cal_axes->isChecked()) {
            axis_slider_->joystick->set_calibration_mode(true);
        }
    }
    // calibrationCaptured signal removed; remote_control manager stores ranges directly

    QCheckBox* button_reverse_ = new QCheckBox(page);
    button_reverse_->setText("Reverse");
    button_reverse_->setObjectName(QStringLiteral("axis_reverse_") + QString::number(axis_id));
    if (axis_mgr) button_reverse_->setChecked(axis_mgr->reversed());
    if (axis_slider_->joystick)
        connect(button_reverse_, &QCheckBox::clicked, axis_slider_->joystick, &remote_control::channel::axis::joystick::manager::reverse);
    // invert state will be stored in remote_control manager and committed to device later
    QComboBox* combobox_role_ = new QComboBox(page);
    combobox_role_->setObjectName(QStringLiteral("axis_role_") + QString::number(axis_id));
    bindRole(combobox_role_, axis_mgr);
    form->addRow(tr("Channel"), combobox_role_);
    form->addRow(button_reverse_);
    auto *minEdit = new QLineEdit(page);
    auto *maxEdit = new QLineEdit(page);
    auto *dzEdit = new QLineEdit(page);
    form->addRow(tr("Minimum"), minEdit);
    form->addRow(tr("Maximum"), maxEdit);
    form->addRow(tr("Deadzone (%)"), dzEdit);
    if (axis_mgr) {
        minEdit->setText(QString::number(axis_mgr->output_min()));
        maxEdit->setText(QString::number(axis_mgr->output_max()));
        dzEdit->setText(QString::number(axis_mgr->output_deadzone() * 100.0));
    }

    // Validation and Save Logic
    auto validateAndSave = [this, axis_id, minEdit, maxEdit, dzEdit, axis_slider_](const QString&) {
        bool minOk, maxOk, dzOk;
        double minVal = minEdit->text().toDouble(&minOk);
        double maxVal = maxEdit->text().toDouble(&maxOk);
        double dzVal = dzEdit->text().toDouble(&dzOk);
        bool valid = true;
        // Deadzone is entered as a percentage [0, 100]; stored internally as [0, 1].
        double dzInternal = dzVal / 100.0;
        if (!dzOk || dzVal < 0.0 || dzVal > 100.0) {
            dzEdit->setStyleSheet("background:#ffcccc");
            valid = false;
        } else {
            dzEdit->setStyleSheet("");
        }
        // Output ranges belong to the channel. MANUAL_CONTROL converts
        // normalized axes to protocol units when packing the message.
        if (!minOk) {
            minEdit->setStyleSheet("background:#ffcccc");
            valid = false;
        } else {
            minEdit->setStyleSheet("");
        }
        if (!maxOk) {
            maxEdit->setStyleSheet("background:#ffcccc");
            valid = false;
        } else {
            maxEdit->setStyleSheet("");
        }
        if (minOk && maxOk && minVal > maxVal) {
            minEdit->setStyleSheet("background:#ffcccc");
            maxEdit->setStyleSheet("background:#ffcccc");
            valid = false;
        }
        if (valid) {
            // Update the manager in-memory immediately so the relay picks up the
            // new range on the very next joystick event.
            if (axis_slider_->joystick) axis_slider_->joystick->set_output_values(minVal, maxVal, dzInternal);
            // Keep CalibrationEntry in sync so that closing and reopening the
            // joystick window restores the current values rather than the stale
            // on-disk ones.  Disk write is deferred to prepareForShutdown /
            // joystick disconnect.
            QJoystickDevice *dev = joysticks->getInputDevice(current_joystick_id);
            if (dev && axis_id < dev->axisCalibration.size()) {
                dev->axisCalibration[axis_id].output_min      = minVal;
                dev->axisCalibration[axis_id].output_max      = maxVal;
                dev->axisCalibration[axis_id].output_deadzone = dzInternal;
            }
        }
    };
    connect(minEdit, &QLineEdit::textChanged, this, validateAndSave);
    connect(maxEdit, &QLineEdit::textChanged, this, validateAndSave);
    connect(dzEdit, &QLineEdit::textChanged, this, validateAndSave);

}

void Joystick_manager::add_button(QTreeWidgetItem *group, int button_id)
{
    auto *page = new QWidget;
    remote_control::manager *bg_mgr = remote_control::global_manager();
    remote_control::channel::button::joystick::manager *button_mgr = nullptr;
    int jsid_btn = -1; // SDL id of selected joystick
    if (bg_mgr) {
        if (joysticks && joysticks->joystickExists(current_joystick_id)) {
            jsid_btn = joysticks->getInputDevice(current_joystick_id)->id;
        }
        if (jsid_btn >= 0) {
            const auto &managers = bg_mgr->buttonManagers();
            for (auto *m : managers) {
                if (m && m->joystick_id() == jsid_btn && m->button_id() == button_id) {
                    button_mgr = m;
                    break;
                }
            }
        }
    }
    // Always ensure a manager exists for this button.
    if (jsid_btn >= 0) {
        if (auto *bg = remote_control::global_manager()) {
            if (!button_mgr)
                button_mgr = bg->ensureButtonManager(jsid_btn, button_id);
        }
    }
    // JoystickButton is kept as a parented (but unlayout-ed) child of page so
    // that findChildren<JoystickButton*>() dedup searches still find it.
    JoystickButton* button_state_ = new JoystickButton(page, button_mgr, jsid_btn, button_id);
    button_state_->hide();

    // The tree keeps showing button activity while another input is selected.
    ButtonLED* led_ = new ButtonLED(page);
    if (button_mgr) {
        connect(button_mgr, &remote_control::channel::button::joystick::manager::unassigned_value_updated,
                led_, [led_](qreal value){ led_->setActive(value > 0.0); },
                Qt::QueuedConnection);
        button_mgr->fetch_update();
    }
    addInput(group, tr("Button %1").arg(button_id), led_, page);
    QComboBox* combobox_role_ = new QComboBox(page);
    combobox_role_->setObjectName(QStringLiteral("button_role_") + QString::number(button_id));
    bindRole(combobox_role_, button_mgr);
    auto *outputLayout = new QFormLayout(page);
    outputLayout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    outputLayout->setSpacing(10);
    outputLayout->addRow(tr("Channel"), combobox_role_);
    QLabel* minLabel  = new QLabel("Min output", page);
    QLabel* maxLabel  = new QLabel("Max output", page);
    QLabel* modeLabel = new QLabel("Mode",       page);
    QLabel* stepLabel = new QLabel("Step",       page);
    QLabel* initLabel = new QLabel("Initial",    page);

    QLineEdit* minEdit  = new QLineEdit(page);
    QLineEdit* maxEdit  = new QLineEdit(page);
    QComboBox* modeCombo = new QComboBox(page);
    modeCombo->addItems({"Default", "Toggle", "Cyclic"});
    QLineEdit* stepEdit  = new QLineEdit(page);
    QLineEdit* initEdit  = new QLineEdit(page);

    // Populate from saved calibration / manager
    double savedMin = 0.0, savedMax = 1.0;
    int    savedMode = 0;
    double savedStep = 1.0, savedInit = 0.0;
    if (button_mgr) {
        savedMin  = button_mgr->output_min();
        savedMax  = button_mgr->output_max();
        savedMode = button_mgr->mode();
        savedStep = button_mgr->cyclic_step();
        savedInit = button_mgr->cyclic_initial();
    }
    minEdit->setText(QString::number(savedMin));
    maxEdit->setText(QString::number(savedMax));
    modeCombo->setCurrentIndex(savedMode);
    stepEdit->setText(QString::number(savedStep));
    initEdit->setText(QString::number(savedInit));
    // Wire output fields -> manager + persist
    auto applyOutputSettings = [this, button_mgr, minEdit, maxEdit, modeCombo, stepEdit, initEdit](){
        if (!button_mgr) return;
        bool okMin, okMax, okStep, okInit;
        double mn = minEdit->text().toDouble(&okMin);
        double mx = maxEdit->text().toDouble(&okMax);
        if (!okMin || !okMax) return;
        button_mgr->set_output_values(mn, mx);
        double st = stepEdit->text().toDouble(&okStep);
        double in = initEdit->text().toDouble(&okInit);
        if (okStep && okInit) button_mgr->set_cyclic_params(st, in);
        button_mgr->set_mode(modeCombo->currentIndex());
        commitRolesToDevice();
    };
    connect(minEdit,   &QLineEdit::editingFinished, this, applyOutputSettings);
    connect(maxEdit,   &QLineEdit::editingFinished, this, applyOutputSettings);
    connect(modeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, applyOutputSettings);
    connect(stepEdit,  &QLineEdit::editingFinished, this, applyOutputSettings);
    connect(initEdit,  &QLineEdit::editingFinished, this, applyOutputSettings);

    outputLayout->addRow(minLabel, minEdit);
    outputLayout->addRow(maxLabel, maxEdit);
    outputLayout->addRow(modeLabel, modeCombo);
    outputLayout->addRow(stepLabel, stepEdit);
    outputLayout->addRow(initLabel, initEdit);
    auto showCyclicRows = [outputLayout, stepEdit, initEdit](int mode) {
        outputLayout->setRowVisible(stepEdit, mode == 2);
        outputLayout->setRowVisible(initEdit, mode == 2);
    };
    connect(modeCombo, &QComboBox::currentIndexChanged, page, showCyclicRows);
    showCyclicRows(modeCombo->currentIndex());

    minEdit->setObjectName(  QStringLiteral("button_outmin_")  + QString::number(button_id));
    maxEdit->setObjectName(  QStringLiteral("button_outmax_")  + QString::number(button_id));
    modeCombo->setObjectName(QStringLiteral("button_mode_")    + QString::number(button_id));
    stepEdit->setObjectName( QStringLiteral("button_step_")    + QString::number(button_id));
    initEdit->setObjectName( QStringLiteral("button_init_")    + QString::number(button_id));
}

void Joystick_manager::selectDevice(int newIndex)
{
    if (current_joystick_id >= 0 && newIndex != current_joystick_id)
    {
        // flush UI state → device struct → disk before rebuilding for new device
        commitRolesToDevice();
    }

    // Only the selected device should receive calibration commands.
    ui->pushButton_cal_axes->setChecked(false);
    ui->pushButton_cal_axes->setEnabled(false);
    for (auto *bar : std::as_const(axisBars_)) {
        if (!bar->joystick) continue;
        disconnect(this, &Joystick_manager::calibration_mode_toggled, bar->joystick,
                   &remote_control::channel::axis::joystick::manager::set_calibration_mode);
        disconnect(this, &Joystick_manager::reset_calibration, bar->joystick,
                   &remote_control::channel::axis::joystick::manager::reset_calibration);
    }

    ui->inputDetails->hide();
    axisBars_.clear();
    povIndicators_.clear();
    ui->inputs->clear();
    while (ui->inputPages->count()) delete ui->inputPages->widget(0);
    current_joystick_id = newIndex;
    ui->controls->setEnabled(newIndex >= 0);
    if (newIndex < 0 || !joysticks->joystickExists(newIndex)) return;
    int numAx = joysticks->getNumAxes(current_joystick_id);
    int numBtn = joysticks->getNumButtons(current_joystick_id);
    QJoystickDevice *dev = joysticks->getInputDevice(current_joystick_id);
    if (!dev) return;
    int numPov = joysticks->getNumPOVs(current_joystick_id);
    if (numAx) {
        auto *group = addInputGroup(tr("Axes"), numAx);
        for (int i = 0; i < numAx; ++i) add_axis(group, i);
    }
    if (numBtn) {
        auto *group = addInputGroup(tr("Buttons"), numBtn);
        for (int i = 0; i < numBtn; ++i) add_button(group, i);
    }
    if (numPov) {
        auto *group = addInputGroup(tr("POV"), numPov);
        for (int i = 0; i < numPov; ++i) {
            auto *row = new QWidget;
            auto *lay = new QFormLayout(row);
            lay->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
            QComboBox *cb = new QComboBox(row);
            cb->setObjectName(QStringLiteral("pov_role_") + QString::number(i));
            lay->addRow(tr("Channel"), cb);
            auto *ind = new POVIndicator(row, dev->id, i);
            povIndicators_.append(ind);
            addInput(group, tr("POV %1").arg(i + 1), ind, row);
            // attach backend manager immediately if available
            attachManagerToPov(ind);
            bindRole(cb, ind->pov);
        }
    }
    // re-enable calibration button for the freshly selected joystick
    ui->pushButton_cal_axes->setEnabled(numAx > 0);
    // keep the roles panel consistent with the new selection
    update_roles_list();
}

void Joystick_manager::commitRolesToDevice()
{
    if (!joysticks || !joysticks->joystickExists(current_joystick_id)) return;
    QJoystickDevice *dev = joysticks->getInputDevice(current_joystick_id);
    if (!dev) return;

    if (ui->inputPages) {
        int numAxes = joysticks->getNumAxes(current_joystick_id);
        if (dev->axisCalibration.size() < numAxes)
            dev->axisCalibration.resize(numAxes);
        QList<JoystickAxisBar*> axisBars = axisBars_;
        for (JoystickAxisBar *bar : axisBars)
        {
            int axis = bar->axisId;
            if (axis >= 0 && axis < dev->axisCalibration.count())
            {
                CalibrationEntry &c = dev->axisCalibration[axis];
                // sync all settings that live in the axis manager
                if (bar->joystick) {
                    c.mapped_role = bar->joystick->role();
                    c.invert = bar->joystick->reversed();
                    c.raw_min = bar->joystick->min_val();
                    c.raw_max = bar->joystick->max_val();
                    c.output_min = bar->joystick->output_min();
                    c.output_max = bar->joystick->output_max();
                    c.output_deadzone = bar->joystick->output_deadzone();
                }
            }
        }
    }
    if (ui->inputPages) {
        int numButtons = joysticks->getNumButtons(current_joystick_id);
        // Do NOT clear buttonRole — managers are nulled after prepareForShutdown(),
        // and clearing would replace saved roles with zeros before saveCalibration runs.
        if (dev->buttonRole.size() < numButtons)
            dev->buttonRole.resize(numButtons);
        if (dev->buttonCalibration.size() < numButtons)
            dev->buttonCalibration.resize(numButtons);
        QList<JoystickButton*> buttons = ui->inputPages->findChildren<JoystickButton*>();
        for (JoystickButton *b : buttons)
        {
            if (!b->button) continue;  // manager nulled (shutdown path) — preserve stored value
            int btn = b->buttonId;
            if (btn >= 0 && btn < dev->buttonRole.count())
                dev->buttonRole[btn] = b->button->role();
            if (btn >= 0 && btn < dev->buttonCalibration.count()) {
                ButtonCalibrationEntry &bc = dev->buttonCalibration[btn];
                bc.output_min     = b->button->output_min();
                bc.output_max     = b->button->output_max();
                bc.mode           = b->button->mode();
                bc.cyclic_step    = b->button->cyclic_step();
                bc.cyclic_initial = b->button->cyclic_initial();
            }
        }
    }
    const auto &povInds = povIndicators_;
    int numPovs = joysticks->getNumPOVs(current_joystick_id);
    // Do NOT clear povRole — same reason as buttonRole above.
    if (dev->povRole.size() < numPovs)
        dev->povRole.resize(numPovs);
    for (POVIndicator *ind : povInds)
    {
        if (!ind->pov) continue;  // manager nulled (shutdown path) — preserve stored value
        int p = ind->povIndex;
        if (p >= 0 && p < dev->povRole.size())
            dev->povRole[p] = ind->pov->role();
    }
    joysticks->saveCalibration(dev->hardwareId);
}

void Joystick_manager::on_pushButton_reset_clicked()
{
    if (joysticks->count() == 0) return;
    ui->pushButton_cal_axes->setChecked(false);
    emit reset_calibration();
    for (auto *bar : std::as_const(axisBars_)) {
        if (!bar->joystick) continue;
        bar->joystick->unset_role(bar->joystick->role());
        bar->joystick->reverse(false);
    }
    for (auto *button : ui->inputPages->findChildren<JoystickButton *>()) {
        if (!button->button) continue;
        button->button->unset_role(button->button->role());
        button->button->reset_output_settings();
    }
    for (auto *ind : std::as_const(povIndicators_))
        if (ind->pov) ind->pov->unset_role(ind->pov->role());

    commitRolesToDevice();
    selectDevice(current_joystick_id);
}

void Joystick_manager::on_pushButton_export_clicked()
{
    if (joysticks->count() == 0) return;
    QJoystickDevice *dev = joysticks->getInputDevice(current_joystick_id);
    if (!dev) return;

    QString filename = QFileDialog::getSaveFileName(this, "Export Calibration", QDir::homePath(), "Joystick Calibration (*.json)");
    if (filename.isEmpty()) return;

    // Direct call to the backend engine to prevent duplication bugs!
    if (joysticks->exportCalibration(dev->hardwareId, filename)) {
        QMessageBox::information(this, "Joystick Manager", "Calibration exported successfully.");
    } else {
        QMessageBox::warning(this, "Joystick Manager", "Failed to export calibration.");
    }
}

void Joystick_manager::on_pushButton_import_clicked()
{
    if (joysticks->count() == 0) return;
    QJoystickDevice *dev = joysticks->getInputDevice(current_joystick_id);
    if (!dev) return;

    QString filename = QFileDialog::getOpenFileName(this, "Import Calibration", QDir::homePath(), "Joystick Calibration (*.json)");
    if (filename.isEmpty()) return;

    // STEP 1: Let the core library cleanly parse and import the string keys to QSettings
    if (!joysticks->importCalibrationToHardware(filename, dev->hardwareId))
    {
        QMessageBox::warning(this, "Joystick Manager", "Failed to import calibration.");
        return;
    }

    // STEP 2: Use the library to read those string settings back into runtime C++ variables
    joysticks->loadCalibration(dev->hardwareId);

    // Update UI and runtime dependencies with the fresh values
    // (Retained from your unique UI orchestration block)
    if (dev)
    {
        // Enforce unique mapping across axes/buttons/POVs in imported data
        {
            QSet<int> used;
            for (int i = 0; i < dev->axisCalibration.count(); ++i)
            {
                int r = dev->axisCalibration[i].mapped_role;
                if (r > 0)
                {
                    if (used.contains(r))
                        dev->axisCalibration[i].mapped_role = -1;
                    else
                    {
                        used.insert(r);
                        clearRoleFromOtherDevices(r); 
                    }
                }
            }
            for (int i = 0; i < dev->buttonRole.count(); ++i)
            {
                int r = dev->buttonRole.at(i);
                if (r > 0)
                {
                    if (used.contains(r))
                        dev->buttonRole[i] = -1;
                    else
                    {
                        used.insert(r);
                        clearRoleFromOtherDevices(r);
                    }
                }
            }
            for (int i = 0; i < dev->povRole.count(); ++i)
            {
                int r = dev->povRole.at(i);
                if (r > 0)
                {
                    if (used.contains(r))
                        dev->povRole[i] = -1;
                    else
                    {
                        used.insert(r);
                        clearRoleFromOtherDevices(r);
                    }
                }
            }
        }
        
        // Persist clean validated configurations automatically
        joysticks->saveCalibration(dev->hardwareId);
        
    }
    if (auto *manager = remote_control::global_manager()) manager->applyDeviceCalibration(dev->hardwareId);
    selectDevice(current_joystick_id);

    QMessageBox::information(this, "Joystick Manager", "Calibration imported and applied successfully.");
}

bool Joystick_manager::eventFilter(QObject *obj, QEvent *ev)
{
    // prevent accidental role changes via mouse wheel on combo boxes
    if (ev->type() == QEvent::Wheel)
    {
        if (qobject_cast<QComboBox*>(obj))
            return true; // eat the event
    }
    return QWidget::eventFilter(obj, ev);
}

void Joystick_manager::on_pushButton_cal_axes_toggled(bool checked)
{
    ui->pushButton_cal_axes->setText(checked ? tr("Finish calibration") : tr("Calibrate axes"));
    emit calibration_mode_toggled(checked);
    if (!checked && joysticks && joysticks->count() > 0)
    {
        // calibration finished; copy ranges/roles/invert state from the remote
        // managers into the persistent QJoystickDevice structure and save.
        commitRolesToDevice();
    }
}

void Joystick_manager::update_roles_list()
{
    // Compute the current assignment list from background managers (all joysticks)
    // and refresh role row visibility; values are kept live by update_role_value.
    QList<int> assigned;
    if (auto *bg = remote_control::global_manager()) {
        for (auto *m : bg->axisManagers())
            if (m && m->role() > 0) assigned.append(m->role());
        for (auto *m : bg->buttonManagers())
            if (m && m->role() > 0) assigned.append(m->role());
        for (auto *m : bg->povManagers())
            if (m && m->role() > 0) assigned.append(m->role());
    }
    on_role_assignments_changed(assigned);
}

void Joystick_manager::build_all_role_rows()
{
    if (!ui) return;
    QLayout *layout = ui->verticalLayout_roles;
    if (!layout) return;

    const QList<remote_control::channel::enums::role> enumVals =
        enum_helpers::get_all_vals_list<remote_control::channel::enums::role>();
    const QList<QString> enumKeys =
        enum_helpers::get_all_keys_list<remote_control::channel::enums::role>();

    for (int i = 0; i < enumVals.count(); ++i) {
        int roleVal = static_cast<int>(enumVals[i]);
        if (roleVal == static_cast<int>(remote_control::channel::enums::UNUSED)) continue;

        QWidget *row = new QWidget(ui->verticalLayout_roles->parentWidget());
        QHBoxLayout *hbox = new QHBoxLayout(row);
        row->setAutoFillBackground(true);
        row->setBackgroundRole(QPalette::Button);
        hbox->setContentsMargins(10, 9, 10, 9);
        hbox->setSpacing(8);

        QLabel *nameLbl = new QLabel(enumKeys[i], row);
        nameLbl->setMinimumWidth(80);
        hbox->addWidget(nameLbl);

        QLabel *valLbl = new QLabel(QStringLiteral("0.000"), row);
        valLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        QFont f = valLbl->font();
        f.setFamily(QStringLiteral("monospace"));
        valLbl->setFont(f);
        valLbl->setMinimumWidth(70);
        hbox->addWidget(valLbl);

        row->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        row->setVisible(false); // hidden until the role is assigned

        layout->addWidget(row);
        roleRows.insert(roleVal, row);
        roleValueLabels.insert(roleVal, valLbl);
    }
    if (QVBoxLayout *vbox = qobject_cast<QVBoxLayout*>(layout))
        vbox->addStretch();
}

// Show/hide pre-built rows based on the list emitted by the background manager.
void Joystick_manager::on_role_assignments_changed(const QList<int>& assigned)
{
    // build rows on first call if not done yet
    if (roleRows.isEmpty()) build_all_role_rows();

    ui->noChannels->setVisible(assigned.isEmpty());
    QSet<int> assignedSet(assigned.begin(), assigned.end());
    for (auto it = roleRows.begin(); it != roleRows.end(); ++it) {
        int roleVal = it.key();
        QWidget *row = it.value();
        if (!row) continue;
        bool show = assignedSet.contains(roleVal);
        row->setVisible(show);
        if (show && roleValueLabels.contains(roleVal) && roleValueLabels[roleVal]) {
            qreal val = remote_control::sharedRoleValues().getValue(roleVal);
            roleValueLabels[roleVal]->setText(QString::number(val, 'f', 3));
        }
    }
}

void Joystick_manager::update_role_value(int role, qreal mappedVal)
{
    if (auto *label = roleValueLabels.value(role))
        label->setText(QString::number(mappedVal, 'f', 3));
}

void Joystick_manager::update_outputs_list()
{
    if (updating_relays) return;
    QScopedValueRollback<bool> guard(updating_relays, true);
    if (!ui) return;

    auto *gm = remote_control::global_manager();
    if (!gm) return;

    // Preserve the selected output by its persistent identity across insertions/removals.
    const QString selectedUid = selected_output_index >= 0 && selected_output_index < m_outputList.size()
        ? m_outputList[selected_output_index].uid : QString();
    m_outputList.clear();
    for (int i = 0; i < gm->relayCount(); ++i) {
        m_outputList.append({false, i, gm->relayName(i), gm->relaySettings(i).uid});
    }
    for (int i = 0; i < gm->commandCount(); ++i) {
        auto cmd = gm->commandSettings(i);
        m_outputList.append({true, i, cmd.name.isEmpty() ? "Command" : cmd.name, cmd.uid});
    }

    const QSignalBlocker blocker(ui->outputs);
    ui->outputs->clear();
    int selected = -1;
    const auto target = newOutputUid.isEmpty() ? selectedUid : newOutputUid;
    newOutputUid.clear();
    for (int i = 0; i < m_outputList.size(); ++i) {
        const auto &entry = m_outputList[i];
        auto *item = new QListWidgetItem(entry.name, ui->outputs);
        item->setData(Qt::UserRole + 1, entry.isCommand ? tr("Commands") : tr("Relay"));
        refresh_output_connectivity(i);
        if (!target.isEmpty() && entry.uid == target) selected = i;
    }
    ui->outputs->setCurrentRow(selected);
    selectOutput(selected);
}

void Joystick_manager::selectOutput(int index)
{
    // Only the current form owns live field labels and plot checkboxes.
    fieldWidgets.clear();
    delete ui->outputDetails->takeWidget();
    auto *gm = remote_control::global_manager();
    const bool valid = gm && index >= 0 && index < m_outputList.size();
    selected_output_index = valid ? index : -1;
    ui->button_remove->setEnabled(valid);
    ui->outputDetails->setVisible(valid);
    if (!valid) return;

    const auto &entry = m_outputList[index];
    auto *detail = new QWidget;
    auto *form = new QFormLayout(detail);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setSpacing(8);
    buildTargetSelectors(form);
    if (entry.isCommand) {
        buildCommandDetailPanel(form, entry.index, gm);
    } else {
        buildRelayDetailPanel(form, entry.index, gm);
    }
    ui->outputDetails->setWidget(detail);
    refreshTargetSelectors();
    syncRelayPlotCheckboxes();
}

void Joystick_manager::toggleOutput(int index, bool enabled)
{
    auto *gm = remote_control::global_manager();
    if (!gm || index < 0 || index >= m_outputList.size()) return;
    const auto &entry = m_outputList[index];
    if (entry.isCommand) {
        auto cmd = gm->commandSettings(entry.index);
        if (cmd.uid == entry.uid && (!enabled || gm->isCommandConnectable(entry.index))) {
            cmd.enabled = enabled;
            gm->updateCommandSettings(entry.index, cmd);
        }
    } else if (gm->relaySettings(entry.index).uid == entry.uid &&
               (!enabled || gm->isRelayConnectable(entry.index))) {
        gm->setRelayUserEnabled(entry.index, enabled);
        gm->saveRelays();
    }
    refresh_output_connectivity(index);
}

void Joystick_manager::buildRelayDetailPanel(QFormLayout *form, int relayIdx, remote_control::manager *gm)
{
    JoystickRelaySettings rs = gm->relaySettings(relayIdx);

    // --- Message Type ---
    QComboBox *msgOpt = new QComboBox(form->parentWidget());
    msgOpt->installEventFilter(this);
    msgOpt->addItems({"Manual control (AUX capable)", "RC channels (telemetry)", "RC channels override"});
    msgOpt->setCurrentIndex((int)rs.msg_option);
    form->addRow("Message Type", msgOpt);
    msgOpt->setObjectName("msgCB");

    // --- Field tree ---
    QTreeWidget *fieldTree = new QTreeWidget(form->parentWidget());
    fieldTree->setHeaderLabels(QStringList{"Field","Role","Value","Plot"});
    fieldTree->setRootIsDecorated(false);
    fieldTree->setMinimumHeight(6 * fontMetrics().height());
    fieldTree->header()->setStretchLastSection(false);
    fieldTree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    fieldTree->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    fieldTree->header()->setSectionResizeMode(2, QHeaderView::Stretch);
    fieldTree->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);

    auto populateFields = [this, relayIdx, fieldTree](int optIdx) {
        fieldTree->clear();
        fieldWidgets.clear();
        auto *gm = remote_control::global_manager();
        if (!gm || relayIdx >= gm->relayCount()) return;
        
        JoystickRelaySettings fieldSettings = gm->relaySettings(relayIdx);
        fieldSettings.msg_option = static_cast<JoystickRelaySettings::msg_opt>(optIdx);
        const auto fields = remote_control::relayFieldNames(fieldSettings);
        
        const auto roles = gm->relayFieldRoles(relayIdx);
        fieldWidgets.resize(fields.size());

        for (int fi = 0; fi < fields.size(); ++fi) {
            QTreeWidgetItem *twItem = new QTreeWidgetItem(fieldTree);
            twItem->setText(0, fields[fi]);
            if (fieldSettings.msg_option == JoystickRelaySettings::mavlink_manual_control) {
                const auto &field = fields[fi];
                twItem->setToolTip(0, field == "z" ? tr("Throttle: 0 to 1")
                    : field.startsWith("button") ? tr("Button bit: 0 released, 1 pressed")
                    : tr("Axis or AUX input: -1 to 1"));
            }

            QComboBox *roleCb = new QComboBox(fieldTree);
            roleCb->installEventFilter(this);
            populateRoleSelector(roleCb);
            roleCb->setCurrentIndex(roleCb->findData(roles.value(fi, 0)));
            
            fieldTree->setItemWidget(twItem, 1, roleCb);
            // Displaying a relay must not write settings or restart its stream.
            auto showValue = [this, gm, relayIdx, fi, fieldTree, twItem](int role) {
                if (role > 0) {
                    auto *label = new QLabel(QString::number(remote_control::sharedRoleValues().getValue(role)));
                    fieldWidgets[fi] = {role, label};
                    fieldTree->setItemWidget(twItem, 2, label);
                } else {
                    fieldWidgets[fi] = {};
                    auto *edit = new QLineEdit(gm->relayFieldValues(relayIdx).value(fi));
                    connect(edit, &QLineEdit::textEdited, edit, [gm, relayIdx, fi](const QString &text) {
                        auto values = gm->relayFieldValues(relayIdx);
                        if (fi >= values.size()) values.resize(fi + 1);
                        values[fi] = text;
                        gm->updateRelayFieldValues(relayIdx, values);
                    });
                    fieldTree->setItemWidget(twItem, 2, edit);
                }
            };
            showValue(roleCb->currentData().toInt());
            connect(roleCb, &QComboBox::currentIndexChanged, roleCb,
                    [gm, relayIdx, fi, roleCb, showValue](int index) {
                const int role = roleCb->itemData(index).toInt();
                auto roles = gm->relayFieldRoles(relayIdx);
                if (fi >= roles.size()) roles.resize(fi + 1);
                roles[fi] = role;
                gm->updateRelayFieldRoles(relayIdx, roles);
                gm->saveRelays();
                showValue(role);
            });

            const QString plotId = remote_control::relayPlotSignalId(fieldSettings, fields[fi]);
            const QString plotLabel = remote_control::relayPlotSignalLabel(gm->relayName(relayIdx), fields[fi]);
            QCheckBox *plotCb = plot_signal_ui_helpers::createPlotCheckBox(fieldTree, plotId, plotLabel);
            fieldTree->setItemWidget(twItem, 3, plotCb);
        }
    };
    populateFields(msgOpt->currentIndex());

    // --- Enable extensions checkbox ---
    QCheckBox *extCb = new QCheckBox("", form->parentWidget());
    extCb->setObjectName("extCB");
    extCb->setChecked(rs.enable_extensions);
    bool isManual = (rs.msg_option == JoystickRelaySettings::mavlink_manual_control);
    extCb->setToolTip("Add AUX1–AUX6 (-1 to 1), extra axes and button bits to MANUAL_CONTROL. PX4 accepts AUX1–AUX6 directly; support for other extensions depends on firmware.");
    form->addRow("AUX / extended inputs", extCb);
    form->setRowVisible(extCb, isManual);
    
    connect(extCb, &QCheckBox::toggled, this, [this, relayIdx, msgOpt, populateFields](bool on) {
        auto *gm = remote_control::global_manager();
        if (!gm || relayIdx >= gm->relayCount()) return;
        JoystickRelaySettings s = gm->relaySettings(relayIdx);
        s.enable_extensions = on;
        gm->updateRelaySettings(relayIdx, s);
        if (!on) {
            // The encoder checks every mapped role, including hidden AUX inputs.
            const auto count = remote_control::relayFieldNames(s).size();
            gm->updateRelayFieldRoles(relayIdx, gm->relayFieldRoles(relayIdx).mid(0, count));
            gm->updateRelayFieldValues(relayIdx, gm->relayFieldValues(relayIdx).mid(0, count));
        }
        populateFields(msgOpt->currentIndex());
        gm->saveRelays();
    });
    
    connect(msgOpt, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
        [this, relayIdx, extCb, form, populateFields](int idx) {
            auto *gm = remote_control::global_manager();
            if (!gm || relayIdx >= gm->relayCount()) return;
            JoystickRelaySettings s = gm->relaySettings(relayIdx);
            s.msg_option = (JoystickRelaySettings::msg_opt)idx;
            gm->updateRelaySettings(relayIdx, s);
            gm->updateRelayFieldRoles(relayIdx, {});
            gm->updateRelayFieldValues(relayIdx, {});
            form->setRowVisible(extCb, idx == (int)JoystickRelaySettings::mavlink_manual_control);
            populateFields(idx);
            gm->saveRelays();
        });

    // --- Update rate ---
    QLineEdit *rateEdit = new QLineEdit(QString::number(rs.update_rate_hz), form->parentWidget());
    connect(rateEdit, &QLineEdit::textChanged, this, [this, relayIdx](const QString &t) {
        auto *gm = remote_control::global_manager();
        if (!gm || relayIdx >= gm->relayCount()) return;
        bool ok; int v = t.toInt(&ok);
        if (ok) {
            JoystickRelaySettings s = gm->relaySettings(relayIdx);
            s.update_rate_hz = static_cast<uint32_t>(v);
            gm->updateRelaySettings(relayIdx, s);
            gm->saveRelays();
        }
    });
    form->addRow(tr("Rate (Hz)"), rateEdit);
    rateEdit->setObjectName("rateEdit");

    // --- Priority ---
    QComboBox *prioCb = new QComboBox(form->parentWidget());
    prioCb->addItems(widget_helpers::Priority::keys);
    prioCb->setCurrentIndex(widget_helpers::Priority::index(
        static_cast<QThread::Priority>(rs.priority)));
    connect(prioCb, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, relayIdx, prioCb]() {
        auto *gm = remote_control::global_manager();
        if (!gm || relayIdx >= gm->relayCount()) return;
        QThread::Priority val;
        if (widget_helpers::Priority::key2value(prioCb->currentText(), val)) {
            JoystickRelaySettings s = gm->relaySettings(relayIdx);
            s.priority = static_cast<int>(val);
            gm->updateRelaySettings(relayIdx, s);
            gm->saveRelays();
        }
    });
    form->addRow("Priority", prioCb);
    prioCb->setObjectName("prioCB");
    form->addRow(fieldTree);
}

void Joystick_manager::buildCommandDetailPanel(QFormLayout *form, int cmdIdx, remote_control::manager *gm)
{
    auto cmd = gm->commandSettings(cmdIdx);

    // --- Arm/Disarm Options (Nested Collapsible Group) ---
    CollapsibleGroup *armGroup = new CollapsibleGroup(form->parentWidget());
    armGroup->setTitle("Arm / Disarm Options");
    armGroup->setCollapsed(false);

    QFormLayout *armForm = new QFormLayout();
    armForm->setContentsMargins(10, 5, 10, 5); // Indent slightly for nested look
    
    QCheckBox *forceArmCb = new QCheckBox();
    forceArmCb->setChecked(cmd.armDisarm.forceArm);
    connect(forceArmCb, &QCheckBox::toggled, this, [this, cmdIdx](bool checked) {
        auto *gm = remote_control::global_manager();
        if (!gm || cmdIdx >= gm->commandCount()) return;
        auto c = gm->commandSettings(cmdIdx);
        c.armDisarm.forceArm = checked;
        gm->updateCommandSettings(cmdIdx, c);
        gm->saveCommands();
    });    
    armForm->addRow("Force Arm:", forceArmCb);
    
    QCheckBox *forceDisarmCb = new QCheckBox();
    forceDisarmCb->setChecked(cmd.armDisarm.forceDisarm);
    connect(forceDisarmCb, &QCheckBox::toggled, this, [this, cmdIdx](bool checked) {
        auto *gm = remote_control::global_manager();
        if (!gm || cmdIdx >= gm->commandCount()) return;
        auto c = gm->commandSettings(cmdIdx);
        c.armDisarm.forceDisarm = checked;
        gm->updateCommandSettings(cmdIdx, c);
        gm->saveCommands();
    });    
    armForm->addRow("Force Disarm:", forceDisarmCb);
    armGroup->setContentLayout(armForm);

    form->addRow(armGroup);
    auto *modeGroup = new CollapsibleGroup(form->parentWidget());
    modeGroup->setTitle("Flight Mode Mapping");
    auto *modeForm = new QFormLayout;
    modeForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto *status = new QLabel(modeGroup);
    status->setWordWrap(true);
    modeForm->addRow(status);
    auto *refreshModes = new QPushButton("Refresh available modes", modeGroup);
    modeForm->addRow(refreshModes);
    connect(refreshModes, &QPushButton::clicked, modeGroup, [gm, cmdIdx]() {
        if (auto *m = gm->commandModes(cmdIdx))
            m->discover();
    });
    for (int role : remote_control::manager::flightModeRoles()) {
        auto *combo = new QComboBox(modeGroup);
        combo->setObjectName(QString("joystickModeRole%1").arg(role));
        auto populate = [gm, cmdIdx, role, combo]() {
            if (cmdIdx >= gm->commandCount())
                return;
            const auto settings = gm->commandSettings(cmdIdx);
            const QString selected = settings.setMode.modeKeys.value(role);
            const QSignalBlocker blocker(combo);
            combo->clear();
            combo->addItem("Automatic (" + remote_control::manager::modeRoleName(role) + ")", QString());
            if (auto *m = gm->commandModes(cmdIdx))
                for (const auto &mode : m->modes())
                    if (!(mode.properties & MAV_MODE_PROPERTY_NOT_USER_SELECTABLE))
                        combo->addItem(FlightModeDiscovery::name(mode), FlightModeDiscovery::key(mode));
            int index = combo->findData(selected);
            if (index < 0) {
                combo->addItem("Unavailable: " + selected.section('/', 2), selected);
                index = combo->count() - 1;
            }
            combo->setCurrentIndex(index);
        };
        populate();
        connect(
            gm, &remote_control::manager::commandModesChanged, combo,
            [populate, uid = cmd.uid](const QString &id) {
                if (id == uid)
                    populate();
            },
            Qt::QueuedConnection);
        connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), combo, [gm, cmdIdx, role, combo](int) {
            if (cmdIdx >= gm->commandCount())
                return;
            auto settings = gm->commandSettings(cmdIdx);
            settings.setMode.modeKeys[role] = combo->currentData().toString();
            gm->updateCommandSettings(cmdIdx, settings);
        });
        modeForm->addRow(remote_control::manager::modeRoleName(role) + " trigger", combo);
    }
    auto updateStatus = [gm, cmdIdx, status]() {
        if (auto *m = gm->commandModes(cmdIdx))
            status->setText(m->status().isEmpty() ? "Modes reported by the selected vehicle. Automatic mappings "
                                                    "match the trigger name; unavailable modes send no command."
                                                  : m->status());
    };
    connect(
        gm, &remote_control::manager::commandModesChanged, status,
        [updateStatus, uid = cmd.uid](const QString &id) {
            if (id == uid)
                updateStatus();
        },
        Qt::QueuedConnection);
    updateStatus();
    modeGroup->setContentLayout(modeForm);
    modeGroup->setCollapsed(false);
    form->addRow(modeGroup);
}

void Joystick_manager::on_button_add_clicked()
{
    auto *gm = remote_control::global_manager();
    if (!gm) return;

    QDialog dialog(this);
    dialog.setWindowTitle("Add Output");
    QVBoxLayout *layout = new QVBoxLayout(&dialog);

    QLabel *label = new QLabel("Select the type of output to add:", &dialog);
    layout->addWidget(label);

    QComboBox *typeCombo = new QComboBox(&dialog);
    typeCombo->addItem(tr("Relay (fixed-rate streaming)"), 0);
    typeCombo->addItem(tr("Commands (arming and flight modes)"), 1);
    layout->addWidget(typeCombo);

    QDialogButtonBox *buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttonBox, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttonBox, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttonBox);

    if (dialog.exec() == QDialog::Accepted) {
        int type = typeCombo->currentData().toInt();
        if (type == 0) {
            JoystickRelaySettings s;
            s.priority = static_cast<int>(QThread::TimeCriticalPriority);
            s.Port_Name.clear();
            s.enabled = false;
            QString name = QString("Remote Control Relay %1").arg(gm->relayCount() + 1);
            gm->addRelay(name, s, {}, {});
            newOutputUid = gm->relaySettings(gm->relayCount() - 1).uid;
        } else if (type == 1) {
            JoystickCommandSettings s;
            s.enabled = false;
            s.name = QString("Commands Relay %1").arg(gm->commandCount() + 1);
            s.Port_Name.clear();
            gm->addCommand(s);
            newOutputUid = gm->commandSettings(gm->commandCount() - 1).uid;
        }
    }
}

void Joystick_manager::on_button_remove_clicked()
{
    auto *gm = remote_control::global_manager();
    if (!gm || selected_output_index < 0 || selected_output_index >= m_outputList.size()) return;

    auto entry = m_outputList[selected_output_index];
    ui->outputs->setCurrentRow(-1);
    if (entry.isCommand) {
        gm->removeCommand(entry.index);
    } else {
        gm->removeRelay(entry.index);
    }
}

void Joystick_manager::renameOutput()
{
    auto *gm = remote_control::global_manager();
    if (!gm || selected_output_index < 0 || selected_output_index >= m_outputList.size()) return;

    auto entry = m_outputList[selected_output_index];
    bool accepted = false;
    const auto text = QInputDialog::getText(this, tr("Rename output"), tr("Name"),
                                            QLineEdit::Normal, entry.name, &accepted).trimmed();
    if (!accepted || text.isEmpty() || text == entry.name) return;
    if (entry.isCommand) {
        auto cmd = gm->commandSettings(entry.index);
        if (cmd.uid != entry.uid) return;
        cmd.name = text;
        gm->updateCommandSettings(entry.index, cmd);
    } else {
        if (gm->relaySettings(entry.index).uid != entry.uid) return;
        gm->setRelayName(entry.index, text);
        gm->saveRelays();
    }
    update_outputs_list();
}

void Joystick_manager::syncRelayPlotCheckboxes()
{
    if (auto *detail = ui->outputDetails->widget())
        plot_signal_ui_helpers::syncPlotCheckBoxes(detail);
}

void Joystick_manager::refresh_output_connectivity(int index)
{
    auto *gm = remote_control::global_manager();
    auto *item = ui->outputs->item(index);
    if (!gm || !item || index < 0 || index >= m_outputList.size()) return;

    const auto &entry = m_outputList[index];
    const bool available = entry.isCommand ? gm->isCommandConnectable(entry.index)
                                           : gm->isRelayConnectable(entry.index);
    const bool enabled = available && (entry.isCommand ? gm->commandSettings(entry.index).enabled
                                                       : gm->relaySettings(entry.index).enabled);
    const QSignalBlocker blocker(ui->outputs);
    item->setFlags(item->flags().setFlag(Qt::ItemIsUserCheckable, available));
    item->setCheckState(enabled ? Qt::Checked : Qt::Unchecked);
    item->setData(Qt::UserRole + 2, !available ? tr("Unavailable") : enabled ? tr("Enabled") : tr("Disabled"));
    item->setToolTip(entry.name + tr("\nDouble-click or right-click to rename."));
}

void Joystick_manager::buildTargetSelectors(QFormLayout *form)
{
    auto add = [this, form](const QString &label, const QString &name) {
        auto *box = new QComboBox(form->parentWidget());
        box->setObjectName(name);
        box->installEventFilter(this);
        form->addRow(label, box);
        return box;
    };
    auto *system = add(tr("System ID"), "sysCB");
    auto *component = add(tr("Component ID"), "compCB");
    auto *port = add(tr("Port to write"), "portCB");

    const auto entry = m_outputList[selected_output_index];
    auto change = [this, entry, system, component, port](QComboBox *box) {
        auto *gm = remote_control::global_manager();
        if (!gm || box->currentIndex() < 0) return;
        auto apply = [&](auto &settings) {
            if (box == system) settings.sysid = system->currentText().toUInt();
            if (box == component) mavlink_enums::get_compid(settings.compid, component->currentText());
            if (box == port) settings.Port_Name = port->currentText();
        };
        if (entry.isCommand) {
            auto settings = gm->commandSettings(entry.index);
            if (settings.uid != entry.uid) return;
            apply(settings);
            gm->updateCommandSettings(entry.index, settings);
        } else {
            auto settings = gm->relaySettings(entry.index);
            if (settings.uid != entry.uid) return;
            apply(settings);
            if (box == port) settings.auto_disabled = false;
            gm->updateRelaySettings(entry.index, settings);
            gm->saveRelays();
        }
        refreshTargetSelectors();
    };
    for (auto *box : {system, component, port})
        connect(box, &QComboBox::currentIndexChanged, box, [change, box] { change(box); });
}

void Joystick_manager::refreshTargetSelectors()
{
    auto *gm = remote_control::global_manager();
    auto *detail = ui->outputDetails->widget();
    if (!gm || !detail || selected_output_index < 0 || selected_output_index >= m_outputList.size()) return;
    const auto &entry = m_outputList[selected_output_index];
    auto sync = [&](const auto &settings) {
        if (settings.uid != entry.uid) return;
        QStringList systems, components;
        for (const auto &target : gm->availableTargets()) {
            systems.append(QString::number(target.system));
            if (target.system == settings.sysid)
                components.append(mavlink_enums::component_label(
                    static_cast<mavlink_enums::mavlink_component_id>(target.component)));
        }
        source_selection::sync(detail->findChild<QComboBox *>("sysCB"), systems,
                               settings.sysid ? QString::number(settings.sysid) : QString(), false);
        source_selection::sync(detail->findChild<QComboBox *>("compCB"), components,
                               settings.compid == mavlink_enums::ALL ? QString()
                                   : mavlink_enums::component_label(settings.compid), false);
        source_selection::sync(detail->findChild<QComboBox *>("portCB"), gm->portNames(), settings.Port_Name, false);
    };
    if (entry.isCommand) sync(gm->commandSettings(entry.index));
    else sync(gm->relaySettings(entry.index));
}
