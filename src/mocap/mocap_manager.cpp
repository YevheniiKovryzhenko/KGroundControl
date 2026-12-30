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

#include "mocap/mocap_manager.h"
#include "general/widget_helpers.h"
#include "hardware_io/connection_manager.h"
#include "hardware_io/joystick_manager.h"
#include "plot/plot_signal_ui_helpers.h"
#include <QCloseEvent>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QListWidget>
#include <QNetworkInterface>
#include <QPainter>
#include <QScrollArea>
#include <QScrollBar>
#include <QSplitter>
#include <QStyledItemDelegate>
#include <QTreeWidget>
#include <QPushButton>
#include <QLabel>
#include <QLineEdit>

namespace
{
constexpr int staleMs = 1000;
bool staleFrame(const MocapFrame &f)
{
    return QDateTime::currentMSecsSinceEpoch() - f.time_ms > staleMs;
}

QString frequency(const MocapFrame &f)
{
    return staleFrame(f) ? QStringLiteral("—") : QString::number(f.freq_hz, 'f', 1);
}

QString tracking(const MocapFrame &f)
{
    if (staleFrame(f))
        return QObject::tr("Stale");
    return f.trackingValid ? QObject::tr("Tracking valid") : QObject::tr("Tracking invalid");
}

QString frameName(int id)
{
    return QObject::tr("Frame %1").arg(id);
}
QString messageName(int type)
{
    return type == mocap_relay_settings::mavlink_odometry ? QStringLiteral("ODOMETRY")
                                                          : QStringLiteral("VISION_POSITION_ESTIMATE");
}

// Keep the wrapped form and its buttons reachable even when a short
// window needs a vertical scrollbar. The splitter can still shrink to fit.
class FormScrollArea final : public QScrollArea
{
public:
    QSize minimumSizeHint() const override
    {
        auto size = QScrollArea::minimumSizeHint();
        if (widget())
            size.setWidth(qMax(widget()->minimumWidth(), widget()->minimumSizeHint().width()) +
                          verticalScrollBar()->sizeHint().width());
        return size;
    }
};

QScrollArea *scrollPage(QWidget *content)
{
    auto *area = new FormScrollArea;
    area->setFrameShape(QFrame::NoFrame);
    area->setWidgetResizable(true);
    area->setWidget(content);
    return area;
}

QComboBox *combo(const QStringList &items = {})
{
    auto *box = new QComboBox;
    box->addItems(items);
    if (items.isEmpty()) {
        // Dynamic device names must not dictate the width of the whole pane.
        box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        box->setMinimumContentsLength(11);
        QObject::connect(box, &QComboBox::currentTextChanged, box, &QWidget::setToolTip);
    } else {
        // Let the form wrap before clipping a known choice, including the longest one.
        box->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        box->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
    }
    return box;
}

QLabel *hint()
{
    auto *label = new QLabel;
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    return label;
}

class SettingsForm final : public QFormLayout
{
public:
    SettingsForm()
    {
        setFieldGrowthPolicy(AllNonFixedFieldsGrow);
        setRowWrapPolicy(WrapLongRows);
        setVerticalSpacing(10);
        setHorizontalSpacing(0);
    }

    using QFormLayout::addRow;
    void addRow(const QString &text, QWidget *field)
    {
        // Include the gap in the label's measured width. Otherwise WrapLongRows
        // can take the gap out of the field just before the row wraps.
        auto *label = new QLabel(text);
        label->setContentsMargins(0, 0, 10, 0);
        label->setBuddy(field);
        QFormLayout::addRow(label, field);
    }
};

int currentId(QListWidget *view, int fallback = -1)
{
    return view->currentItem() ? view->currentItem()->data(Qt::UserRole).toInt() : fallback;
}

// Reconcile by ID. Keep existing items, scroll position and selection on live updates.
template <typename Populate>
void syncRows(QListWidget *list, const QList<int> &ids, Populate populate, bool selectFirst = true)
{
    QSignalBlocker blocker(list);
    const int selected = currentId(list);
    int row = 0, restore = -1;
    for (int id : ids) {
        while (list->item(row) && list->item(row)->data(Qt::UserRole).toInt() < id)
            delete list->takeItem(row);
        if (!list->item(row) || list->item(row)->data(Qt::UserRole).toInt() != id) {
            auto *item = new QListWidgetItem;
            item->setData(Qt::UserRole, id);
            list->insertItem(row, item);
        }
        populate(list->item(row), id);
        if (id == selected)
            restore = row;
        ++row;
    }
    while (list->count() > row)
        delete list->takeItem(row);
    if (restore < 0 && row && selectFirst)
        restore = 0;
    if (list->currentRow() != restore)
        list->setCurrentRow(restore);
}

class FrameRow final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    enum Role { Frequency = Qt::UserRole + 1, State, Age, Valid, Stale };
    QSize sizeHint(const QStyleOptionViewItem &o, const QModelIndex &) const override
    {
        return {1, 2 * o.fontMetrics.height() + 18};
    }
    void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &index) const override
    {
        p->save();
        const auto &palette = o.palette;
        widget_helpers::PanelStyle::paintDataRow(p, o);
        p->setPen(palette.color(QPalette::Text));
        p->setFont(o.font);
        QRect line = o.rect.adjusted(10, 8, -10, -8);
        line.setHeight(o.fontMetrics.height());
        auto draw = [&](QString left, QString right) {
            int width = qMin(line.width() / 2, o.fontMetrics.horizontalAdvance(right) + 4);
            p->drawText(line, Qt::AlignRight | Qt::AlignVCenter,
                        o.fontMetrics.elidedText(right, Qt::ElideRight, width));
            p->drawText(line, Qt::AlignLeft | Qt::AlignVCenter,
                        o.fontMetrics.elidedText(left, Qt::ElideRight, line.width() - width - 5));
        };
        draw(index.data().toString(), index.data(Frequency).toString());
        line.translate(0, line.height() + 2);
        const int radius = qMax(3, line.height() / 5);
        const QColor color = index.data(Stale).toBool()   ? palette.color(QPalette::Mid)
                             : index.data(Valid).toBool() ? QColor("#269966")
                                                          : QColor("#db5656");
        p->setRenderHint(QPainter::Antialiasing);
        p->setBrush(color);
        p->setPen(Qt::NoPen);
        p->drawEllipse(QPoint(line.left() + radius, line.center().y()), radius, radius);
        line.adjust(2 * radius + 6, 0, 0, 0);
        p->setPen(palette.color(QPalette::Text));
        p->setOpacity(.85);
        draw(index.data(State).toString(), index.data(Age).toString());
        p->restore();
    }
};

QTreeWidget *tree()
{
    auto *view = new QTreeWidget;
    view->setColumnCount(3);
    view->setHeaderLabels({QObject::tr("Name"), QObject::tr("Value"), QObject::tr("Plot")});
    view->setIndentation(16);
    widget_helpers::PanelStyle::tree(view, widget_helpers::PanelStyle::Tree::Fields);
    view->header()->setSectionsClickable(false);
    view->header()->setStretchLastSection(false);
    view->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    view->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    view->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    return view;
}
} // namespace

mocap_manager::mocap_manager(MocapService *service, connection_manager *ports, mavlink_manager *mavlink)
    : service_(service), ports_(ports), mavlink_(mavlink)
{
    setObjectName("mocap_manager");
    setWindowTitle(tr("Motion Capture Manager"));
    setWindowIcon(QIcon(":/resources/Images/Logo/KGC_Logo.png"));
    resize(1180, 680);
    auto *layout = new QVBoxLayout(this);
    auto *bar = new QHBoxLayout;
    layout->addLayout(bar);
    status_ = new QLabel;
    status_->setTextFormat(Qt::PlainText);
    status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    simStatus_ = new QLabel;
    frameCount_ = new QLabel;
    stopAll_ = new QPushButton(tr("Stop all"));
    stopAll_->setToolTip(
        tr("Close the socket, stop simulation and disable all relays. Keep their configuration."));
    bar->addWidget(status_, 1);
    bar->addWidget(simStatus_);
    bar->addSpacing(12);
    bar->addWidget(frameCount_);
    bar->addWidget(stopAll_);
    tabs_ = new QTabWidget;
    widget_helpers::PanelStyle::tabs(tabs_);
    layout->addWidget(tabs_, 1);
    tabs_->addTab(capturePage(), tr("Motion Capture"));
    tabs_->addTab(bridgePage(), tr("Data Bridge"));
    connect(stopAll_, &QPushButton::clicked, this, [this] {
        service_->stopAll();
        simHint_->clear();
        refresh();
    });
    connect(&timer_, &QTimer::timeout, this, &mocap_manager::refresh);
    connect(tabs_, &QTabWidget::currentChanged, this, &mocap_manager::refresh);
    connect(service_, &MocapService::relaysChanged, this, [this] { targetsDirty_ = true; });
    connect(mavlink_, &mavlink_manager::source_endpoints_changed, this, [this] { targetsDirty_ = true; });
    connect(ports_, &connection_manager::port_renamed, this, [this](quint64, QString oldName, QString name) {
        int index = output_->findText(oldName);
        if (index >= 0)
            output_->setItemText(index, name);
    });
    QSettings s;
    s.beginGroup("mocap_manager");
    captureSplit_->restoreState(s.value("captureSplitter").toByteArray());
    bridgeSplit_->restoreState(s.value("bridgeSplitter").toByteArray());
    timer_.setInterval(1000 / refreshRate_->value());
}

void mocap_manager::closeEvent(QCloseEvent *event)
{
    QSettings s;
    s.beginGroup("mocap_manager");
    s.setValue("captureSplitter", captureSplit_->saveState());
    s.setValue("bridgeSplitter", bridgeSplit_->saveState());
    event->accept();
}
void mocap_manager::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    targetsDirty_ = true;
    refresh();
    timer_.start();
}
void mocap_manager::hideEvent(QHideEvent *event)
{
    timer_.stop();
    QWidget::hideEvent(event);
}

QWidget *mocap_manager::capturePage()
{
    captureSplit_ = new QSplitter;
    captureSplit_->setChildrenCollapsible(false);
    auto *sources = new QTabWidget(captureSplit_);
    widget_helpers::PanelStyle::tabs(sources);
    sources->addTab(scrollPage(connectionPage()), tr("Connection"));
    sources->addTab(scrollPage(simulationPage()), tr("Simulation"));
    if (service_->simulation().enabled && !service_->listening())
        sources->setCurrentIndex(1);
    auto *browser = new QWidget(captureSplit_);
    auto *layout = new QVBoxLayout(browser);
    layout->setContentsMargins(0, 0, 0, 0);
    frameSearch_ = new QLineEdit;
    frameSearch_->setPlaceholderText(tr("Search frames"));
    frameSearch_->setClearButtonEnabled(true);
    layout->addWidget(frameSearch_);
    frames_ = new QListWidget;
    frames_->setObjectName("frames");
    widget_helpers::PanelStyle::list(frames_, widget_helpers::PanelStyle::List::Data);
    frames_->setItemDelegate(new FrameRow(frames_));
    layout->addWidget(frames_, 1);
    auto *details = new QWidget(captureSplit_);
    auto *right = new QVBoxLayout(details);
    right->setContentsMargins(0, 0, 0, 0);
    frameTitle_ = new QLabel;
    frameTitle_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    frameTitle_->setMargin(4);
    frameTitle_->setWordWrap(true);
    right->addWidget(frameTitle_);
    frameTabs_ = new QTabWidget;
    widget_helpers::PanelStyle::tabs(frameTabs_);
    right->addWidget(frameTabs_, 1);
    right->setAlignment(Qt::AlignTop);
    measurements_ = tree();
    diagnostics_ = tree();
    // Reserve space for the longest field, a full epoch timestamp and Plot.
    const auto metrics = diagnostics_->fontMetrics();
    diagnostics_->setMinimumWidth(metrics.horizontalAdvance(tr("Timestamp (ms)")) +
                                  metrics.horizontalAdvance("0000000000000") +
                                  metrics.horizontalAdvance(tr("Plot")) + 2 * diagnostics_->indentation() +
                                  diagnostics_->verticalScrollBar()->sizeHint().width() + 40);
    frameTabs_->addTab(measurements_, tr("Measurements"));
    frameTabs_->addTab(diagnostics_, tr("Diagnostics"));
    connect(frameTabs_, &QTabWidget::currentChanged, this, &mocap_manager::refreshMeasurements);
    connect(frames_, &QListWidget::currentItemChanged, this, &mocap_manager::refreshMeasurements);
    connect(frameSearch_, &QLineEdit::textChanged, this, &mocap_manager::refreshFrames);
    connect(&PlotSignalRegistry::instance(), &PlotSignalRegistry::signalsChanged, this,
            [this] { plot_signal_ui_helpers::syncPlotCheckBoxes(frameTabs_); });
    captureSplit_->setSizes({325, 345, 465});
    return captureSplit_;
}

QWidget *mocap_manager::connectionPage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setSpacing(10);
    networkForm_ = new QWidget;
    auto *fields = new SettingsForm;
    fields->setContentsMargins(0, 0, 0, 0);
    networkForm_->setLayout(fields);
    layout->addWidget(networkForm_);
    const auto &saved = service_->network();
    family_ = combo({"IPv4", "IPv6"});
    family_->setCurrentIndex(saved.use_ipv6);
    group_ = combo();
    host_ = combo();
    local_ = combo();
    for (auto *box : {group_, host_, local_})
        box->setEditable(true);
    refreshAddresses();
    group_->setCurrentText(saved.multicast_address);
    host_->setCurrentText(saved.host_address);
    local_->setCurrentText(saved.local_address);
    port_ = new QSpinBox;
    port_->setRange(1, 65535);
    port_->setValue(saved.local_port);
    rotation_ = combo({tr("None"), tr("Y-up → NED"), tr("Z-up → NED")});
    rotation_->setCurrentIndex(saved.data_rotation);
    fields->addRow(tr("Protocol"), family_);
    fields->addRow(tr("Multicast group"), group_);
    fields->addRow(tr("Host address"), host_);
    fields->addRow(tr("Local address"), local_);
    fields->addRow(tr("Local port"), port_);
    fields->addRow(tr("Output rotation"), rotation_);
    auto *addresses = new QPushButton(tr("Refresh addresses"));
    fields->addRow(addresses);
    connect(family_, &QComboBox::currentIndexChanged, this, &mocap_manager::refreshAddresses);
    connect(addresses, &QPushButton::clicked, this, &mocap_manager::refreshAddresses);
    socket_ = new QPushButton;
    layout->addWidget(socket_);
    connect(socket_, &QPushButton::clicked, this, &mocap_manager::toggleSocket);
    networkHint_ = hint();
    layout->addWidget(networkHint_);
    auto *advanced = new CollapsibleGroup;
    advanced->setTitle(tr("Advanced settings"));
    auto *options = new SettingsForm;
    options->setContentsMargins(0, 0, 0, 0);
    priority_ = combo(widget_helpers::Priority::keys);
    priority_->setCurrentIndex(widget_helpers::Priority::index(service_->priority()));
    refreshRate_ = new QSpinBox;
    refreshRate_->setRange(1, 120);
    refreshRate_->setSuffix(tr(" Hz"));
    refreshRate_->setValue(QSettings().value("mocap_manager/inspector/refresh_rate_hz", 30).toInt());
    connect(refreshRate_, &QSpinBox::valueChanged, this, [this](int rate) {
        timer_.setInterval(1000 / rate);
        QSettings().setValue("mocap_manager/inspector/refresh_rate_hz", rate);
    });
    options->addRow(tr("Acquisition priority"), priority_);
    options->addRow(tr("Display refresh"), refreshRate_);
    advanced->setContentLayout(options);
    // The default fixed content height only fits the unwrapped form.
    auto *content = options->parentWidget();
    content->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    // Reserve the expanded width while collapsed so opening it never shifts the splitter.
    const auto margins = advanced->layout()->contentsMargins();
    advanced->setMinimumWidth(content->minimumSizeHint().width() + margins.left() + margins.right());
    layout->addWidget(advanced);
    layout->addStretch();
    return page;
}

void mocap_manager::refreshAddresses()
{
    const bool ipv6 = family_->currentIndex() == 1;
    const auto family = ipv6 ? QAbstractSocket::IPv6Protocol : QAbstractSocket::IPv4Protocol;
    const bool preserve = sender() != family_;
    const auto addresses = QNetworkInterface::allAddresses();
    for (auto *box : {host_, local_, group_}) {
        const auto previous = box->currentText();
        box->clear();
        if (box == group_)
            box->addItems(ipv6 ? QStringList{"ff15::1511", "ff02::1"}
                               : QStringList{MULTICAST_ADDRESS, "224.0.0.1"});
        else {
            box->addItem(box == host_ ? (ipv6 ? "::1" : "127.0.0.1") : (ipv6 ? "::" : "0.0.0.0"));
            for (const auto &address : addresses)
                if (address.protocol() == family && box->findText(address.toString()) < 0)
                    box->addItem(address.toString());
        }
        if (preserve && !previous.isEmpty())
            box->setCurrentText(previous);
    }
}

void mocap_manager::toggleSocket()
{
    if (service_->listening())
        service_->closeSocket();
    else {
        mocap_settings settings;
        settings.use_ipv6 = family_->currentIndex() == 1;
        settings.local_port = port_->value();
        settings.host_address = host_->currentText().trimmed();
        settings.local_address = local_->currentText().trimmed();
        settings.multicast_address = group_->currentText().trimmed();
        settings.data_rotation = static_cast<mocap_rotation>(rotation_->currentIndex());
        QThread::Priority priority = QThread::NormalPriority;
        widget_helpers::Priority::key2value(priority_->currentText(), priority);
        service_->open(settings, priority);
    }
    refresh();
}

QWidget *mocap_manager::simulationPage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setSpacing(10);
    simToggle_ = new QPushButton;
    simToggle_->setObjectName("simulationToggle");
    layout->addWidget(simToggle_);
    auto *settings = new SettingsForm;
    simId_ = new QSpinBox;
    simId_->setRange(0, 256);
    radius_ = new QDoubleSpinBox;
    period_ = new QDoubleSpinBox;
    for (auto *input : {radius_, period_}) {
        input->setDecimals(3);
        input->setMaximum(1000000);
    }
    period_->setMinimum(.011);
    radius_->setSuffix(tr(" m"));
    period_->setSuffix(tr(" s"));
    settings->addRow(tr("Frame ID"), simId_);
    settings->addRow(tr("Radius"), radius_);
    settings->addRow(tr("Period"), period_);
    layout->addLayout(settings);
    auto *actions = new QHBoxLayout;
    auto *reset = new QPushButton(tr("Reset"));
    auto *apply = new QPushButton(tr("Apply"));
    apply->setToolTip(tr("Save settings and restart the trajectory if simulation is running."));
    actions->addWidget(reset);
    actions->addWidget(apply);
    layout->addLayout(actions);
    simHint_ = hint();
    connect(simId_, &QSpinBox::valueChanged, simHint_, &QLabel::clear);
    connect(period_, &QDoubleSpinBox::valueChanged, simHint_, &QLabel::clear);
    connect(radius_, &QDoubleSpinBox::valueChanged, simHint_, &QLabel::clear);
    layout->addWidget(simHint_);
    auto *description = hint();
    description->setText(tr("Simulates takeoff, three circular laps and landing at 60 Hz. No socket is required. "
                            "Use a frame ID distinct from live tracking."));
    layout->addWidget(description);
    layout->addStretch();
    loadSimulation(service_->simulation());
    connect(reset, &QPushButton::clicked, this, [this] { loadSimulation({}); });
    connect(apply, &QPushButton::clicked, this, [this] { applySimulation(service_->simulation().enabled); });
    connect(simToggle_, &QPushButton::clicked, this, [this] {
        if (!service_->simulation().enabled)
            applySimulation(true);
        else {
            auto s = service_->simulation();
            s.enabled = false;
            service_->simulate(s);
            simHint_->clear();
            refresh();
        }
    });
    return page;
}

void mocap_manager::loadSimulation(const fake_mocap_settings &s)
{
    simId_->setValue(s.frame_id);
    radius_->setValue(s.radius_m);
    period_->setValue(s.period_s);
    simHint_->clear();
}

void mocap_manager::applySimulation(bool enable)
{
    fake_mocap_settings s;
    s.enabled = enable;
    s.frame_id = simId_->value();
    s.radius_m = radius_->value();
    s.period_s = period_->value();
    if (enable && snapshot_.frames.contains(s.frame_id) && !snapshot_.frames.value(s.frame_id).simulated) {
        simHint_->setText(tr("This frame ID belongs to a live source. Choose another ID."));
        return;
    }
    simHint_->setText(service_->simulate(s) ? tr("Settings applied.") : tr("Check the simulation settings."));
    refresh();
}

void mocap_manager::refresh()
{
    auto next = service_->snapshot();
    // Refresh selector models only on identity changes. Rebuilding an open
    // combo box on every sample would interrupt editing.
    if (!targetsDirty_) {
        targetsDirty_ = next.frames.size() != snapshot_.frames.size();
        for (const auto &frame : std::as_const(next.frames)) {
            const auto old = snapshot_.frames.constFind(frame.id);
            if (old == snapshot_.frames.cend() || old->simulated != frame.simulated) {
                targetsDirty_ = true;
                break;
            }
        }
    }
    snapshot_ = std::move(next);
    const bool open = service_->listening();
    const auto &sim = service_->simulation();
    networkForm_->setEnabled(!open);
    priority_->setEnabled(!open);
    socket_->setText(open ? tr("Close socket") : tr("Open socket"));
    simToggle_->setText(sim.enabled ? tr("Stop simulation") : tr("Start simulation"));
    const bool stale =
        snapshot_.lastPacket && QDateTime::currentMSecsSinceEpoch() - snapshot_.lastPacket > staleMs;
    QString status = tr("UDP disconnected");
    if (!service_->error().isEmpty())
        status = tr("UDP connection error");
    if (open) {
        const auto &n = service_->network();
        const QString state = !snapshot_.lastPacket ? tr("Listening")
                              : stale               ? tr("No recent data")
                                                    : tr("Receiving");
        status = tr("%1   ·   %2   ·   %3   ·   UDP %4")
                     .arg(state, n.host_address, n.multicast_address)
                     .arg(n.local_port);
    }
    status_->setText(status);
    status_->setToolTip(status);
    networkHint_->setText(open && (!snapshot_.lastPacket || stale)
                              ? tr("Waiting for packets. Check the sender, interface and UDP firewall settings.")
                              : service_->error());
    networkHint_->setVisible(!networkHint_->text().isEmpty());
    simStatus_->setText(!sim.enabled         ? QString()
                        : snapshot_.conflict ? tr("Simulation paused · ID conflict")
                                             : tr("Simulating frame %1").arg(sim.frame_id));
    frameCount_->setText(snapshot_.frames.size() == 1 ? tr("1 frame")
                                                      : tr("%1 frames").arg(snapshot_.frames.size()));
    const auto &routes = service_->relays();
    stopAll_->setEnabled(open || sim.enabled ||
                         std::any_of(routes.cbegin(), routes.cend(), [](const auto &r) { return r.enabled; }));
    if (tabs_->currentIndex() == 0)
        refreshFrames();
    else {
        refreshGroups();
        refreshRelays();
    }
}

void mocap_manager::refreshFrames()
{
    QList<int> ids;
    const auto query = frameSearch_->text().trimmed();
    for (const auto &f : std::as_const(snapshot_.frames))
        if (frameName(f.id).contains(query, Qt::CaseInsensitive) ||
            (f.simulated && tr("Simulated").contains(query, Qt::CaseInsensitive)))
            ids << f.id;
    // Keep search reachable when a filter alone hides all rows.
    captureSplit_->widget(1)->setVisible(!snapshot_.frames.isEmpty());
    syncRows(frames_, ids, [&](auto *item, int id) {
        const auto f = snapshot_.frames.value(id);
        item->setText(frameName(id) + (f.simulated ? tr(" · Simulated") : QString()));
        item->setData(FrameRow::Stale, staleFrame(f));
        item->setData(FrameRow::Valid, f.trackingValid);
        item->setData(FrameRow::Frequency, tr("%1 Hz").arg(frequency(f)));
        item->setData(FrameRow::State, tracking(f));
        item->setData(FrameRow::Age, tr("%1 ms").arg(f.displayAgeMs));
        item->setToolTip(item->text() + " · " + tracking(f));
    });
    refreshMeasurements();
}

void mocap_manager::refreshMeasurements()
{
    const int id = currentId(frames_);
    captureSplit_->widget(2)->setVisible(id >= 0);
    if (id != inspected_) {
        fields_.clear();
        measurements_->clear();
        diagnostics_->clear();
        inspected_ = id;
        if (id >= 0) {
            auto group = [&](QTreeWidget *view, QString name) {
                auto *section = new QTreeWidgetItem(view, {name});
                section->setFirstColumnSpanned(true);
                section->setExpanded(true);
                return section;
            };
            auto field = [&](QTreeWidgetItem *section, QString label, QString path) {
                auto *row = new QTreeWidgetItem(section, {label});
                fields_.insert(path, row);
                auto *view = section->treeWidget();
                auto *check = plot_signal_ui_helpers::createPlotCheckBox(
                    view, QString("mocap/%1/%2").arg(id).arg(path), QString("Mocap | %1 %2").arg(id).arg(label));
                view->setItemWidget(row, 2, check);
            };
            auto *position = group(measurements_, tr("Position (m)"));
            for (QString axis : {"x", "y", "z"})
                field(position, axis.toUpper(), "pos/" + axis);
            auto *angles = group(measurements_, tr("Euler angles (rad)"));
            field(angles, tr("Roll"), "euler/roll");
            field(angles, tr("Pitch"), "euler/pitch");
            field(angles, tr("Yaw"), "euler/yaw");
            auto *quat = group(measurements_, tr("Quaternion"));
            for (QString axis : {"qx", "qy", "qz", "qw"})
                field(quat, axis, "quat/" + axis);
            quat->setExpanded(false);
            auto *info = group(diagnostics_, tr("Frame information"));
            field(info, tr("Timestamp (ms)"), "time_ms");
            field(info, tr("Frequency (Hz)"), "freq_hz");
            field(info, tr("Tracking valid"), "trackingValid");
            field(info, tr("Frame age (ms)"), "common/frame_age_ms");
            auto *queue = group(diagnostics_, tr("Acquisition queue (shared)"));
            field(queue, tr("Bytes"), "common/queue/bytes");
            field(queue, tr("Frames"), "common/queue/frames");
        }
    }
    if (id < 0)
        return;
    const auto f = snapshot_.frames.value(id);
    frameTitle_->setText(frameName(id) + "  ·  " + tracking(f) + (f.simulated ? tr("  ·  Simulated") : QString()));
    auto set = [this](QString key, QString value) { fields_.value(key)->setText(1, value); };
    auto number = [&](QString key, double value) { set(key, QString::number(value, 'f', 6)); };
    if (frameTabs_->currentIndex() == 0) {
        number("pos/x", f.x);
        number("pos/y", f.y);
        number("pos/z", f.z);
        number("quat/qx", f.qx);
        number("quat/qy", f.qy);
        number("quat/qz", f.qz);
        number("quat/qw", f.qw);
        number("euler/roll", f.roll);
        number("euler/pitch", f.pitch);
        number("euler/yaw", f.yaw);
    } else {
        set("time_ms", QString::number(f.time_ms));
        set("freq_hz", frequency(f));
        set("trackingValid", f.trackingValid ? tr("Yes") : tr("No"));
        set("common/frame_age_ms", QString::number(f.displayAgeMs));
        set("common/queue/bytes", QString::number(snapshot_.bytes));
        set("common/queue/frames", QString::number(snapshot_.queued));
    }
}

QWidget *mocap_manager::bridgePage()
{
    bridgeSplit_ = new QSplitter;
    bridgeSplit_->setChildrenCollapsible(false);
    groups_ = new QListWidget;
    widget_helpers::PanelStyle::list(groups_, widget_helpers::PanelStyle::List::Groups);
    bridgeSplit_->addWidget(groups_);
    auto *browser = new QWidget(bridgeSplit_);
    auto *middle = new QVBoxLayout(browser);
    middle->setContentsMargins(0, 0, 0, 0);
    auto *actions = new QHBoxLayout;
    relaySearch_ = new QLineEdit;
    relaySearch_->setPlaceholderText(tr("Search relays"));
    relaySearch_->setClearButtonEnabled(true);
    auto *add = new QPushButton(tr("Add relay"));
    relaySearch_->setMinimumWidth(relaySearch_->sizeHint().width());
    actions->addWidget(relaySearch_, 1);
    actions->addWidget(add);
    middle->addLayout(actions);
    relays_ = new QListWidget;
    relays_->setObjectName("relays");
    widget_helpers::installConnectionRows(relays_);
    middle->addWidget(relays_, 1);
    relayTabs_ = new QTabWidget;
    widget_helpers::PanelStyle::tabs(relayTabs_);
    bridgeSplit_->addWidget(relayTabs_);
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setSpacing(10);
    auto *fields = new SettingsForm;
    source_ = combo();
    system_ = combo();
    component_ = combo();
    output_ = combo();
    message_ = combo({messageName(0), messageName(1)});
    rate_ = new QSpinBox;
    rate_->setRange(0, 1000);
    rate_->setSuffix(tr(" Hz"));
    rate_->setSpecialValueText(tr("On arrival"));
    relayPriority_ = combo(widget_helpers::Priority::keys);
    fields->addRow(tr("Source frame"), source_);
    fields->addRow(tr("System ID"), system_);
    fields->addRow(tr("Component ID"), component_);
    fields->addRow(tr("Output port"), output_);
    fields->addRow(tr("Message type"), message_);
    fields->addRow(tr("Stream rate"), rate_);
    fields->addRow(tr("Priority"), relayPriority_);
    layout->addLayout(fields);
    auto *buttons = new QHBoxLayout;
    revert_ = new QPushButton;
    apply_ = new QPushButton;
    buttons->addWidget(revert_);
    buttons->addWidget(apply_);
    layout->addLayout(buttons);
    remove_ = new QPushButton(tr("Delete relay"));
    layout->addWidget(remove_);
    missingTarget_ = hint();
    missingTarget_->setText(tr("Select an available frame, system, component and output port."));
    layout->addWidget(missingTarget_);
    relayHint_ = hint();
    layout->addWidget(relayHint_);
    layout->addStretch();
    relayTabs_->addTab(scrollPage(page), tr("Configuration"));
    auto *details = new QWidget;
    auto *detailLayout = new QVBoxLayout(details);
    detailLayout->setSpacing(10);
    auto section = [detailLayout](const QString &title) {
        auto *heading = new QLabel(title);
        auto font = heading->font();
        font.setBold(true);
        heading->setFont(font);
        detailLayout->addWidget(heading);

        auto *body = new QFrame;
        body->setObjectName("relaySection");
        body->setStyleSheet("QFrame#relaySection { background-color: rgba(0, 0, 0, 27); }");
        auto *form = new SettingsForm;
        form->setContentsMargins(8, 8, 8, 8);
        body->setLayout(form);
        detailLayout->addWidget(body);
        return form;
    };
    auto field = [](SettingsForm *form, const QString &label) {
        auto *value = new QLabel;
        value->setTextFormat(Qt::PlainText);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        form->addRow(label, value);
        return value;
    };
    auto *sourceInfo = section(tr("Source"));
    relaySource_ = field(sourceInfo, tr("Frame"));
    relayTracking_ = field(sourceInfo, tr("Tracking"));
    relayFrequency_ = field(sourceInfo, tr("Frequency"));
    relayAge_ = field(sourceInfo, tr("Frame age"));
    auto *relayInfo = section(tr("Relay"));
    relayStatus_ = field(relayInfo, tr("Status"));
    relayPort_ = field(relayInfo, tr("Output port"));
    relayPort_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    relayPort_->setWordWrap(true);
    relayPortState_ = field(relayInfo, tr("Port state"));
    relaySystem_ = field(relayInfo, tr("System ID"));
    relayComponent_ = field(relayInfo, tr("Component ID"));
    relayMessage_ = field(relayInfo, tr("Message type"));
    relayRate_ = field(relayInfo, tr("Stream rate"));
    detailLayout->addStretch();
    relayTabs_->addTab(scrollPage(details), tr("Details"));
    connect(relayTabs_, &QTabWidget::currentChanged, this, [this](int index) {
        if (index == 1)
            refreshRelays();
    });
    bridgeSplit_->setSizes({220, 505, 420});

    connect(groups_, &QListWidget::currentItemChanged, this, [this] {
        adding_ = false;
        refreshRelays();
    });
    connect(relaySearch_, &QLineEdit::textChanged, this, &mocap_manager::refreshRelays);
    connect(relays_, &QListWidget::currentItemChanged, this, [this] {
        adding_ = false;
        loadRelay(currentId(relays_, 0));
    });
    connect(relays_, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
        service_->setEnabled(item->data(Qt::UserRole).toInt(), item->checkState() == Qt::Checked);
        refreshRelays();
    });
    for (auto *box : {source_, component_, output_})
        connect(box, &QComboBox::currentIndexChanged, this, &mocap_manager::updateApply);
    connect(system_, &QComboBox::currentIndexChanged, this, [this] {
        component_->clear();
        component_->setProperty("selectedSource", QVariant());
        refreshTargets();
    });
    connect(add, &QPushButton::clicked, this, [this] {
        QSignalBlocker block(relays_);
        relays_->setCurrentRow(-1);
        adding_ = true;
        loadRelay(0);
    });
    connect(apply_, &QPushButton::clicked, this, &mocap_manager::applyRelay);
    connect(revert_, &QPushButton::clicked, this, [this] {
        adding_ = false;
        if (editing_)
            loadRelay(editing_);
        else
            refreshRelays();
    });
    connect(remove_, &QPushButton::clicked, this, [this] {
        if (editing_)
            service_->removeRelay(editing_);
        refreshGroups();
        refreshRelays();
    });
    return bridgeSplit_;
}

void mocap_manager::refreshGroups()
{
    QList<int> ids = snapshot_.frames.keys();
    for (const auto &r : service_->relays())
        if (!ids.contains(r.frameid))
            ids << r.frameid;
    std::sort(ids.begin(), ids.end());
    ids.prepend(-1);
    syncRows(groups_, ids, [this](auto *item, int id) {
        auto label = id < 0 ? tr("All relays") : frameName(id);
        if (id >= 0 && !snapshot_.frames.contains(id))
            label += tr(" · Offline");
        item->setText(label);
        item->setTextAlignment(Qt::AlignCenter);
        item->setToolTip(label);
    });
}

QString mocap_manager::relayState(const mocap_relay_settings &r) const
{
    if (!r.enabled)
        return tr("Disabled");
    if (!ports_->is_enabled(r.Port_Name))
        return tr("Port offline");
    if (!snapshot_.frames.contains(r.frameid))
        return tr("Waiting for frame");
    const auto f = snapshot_.frames.value(r.frameid);
    if (f.simulated != r.simulated)
        return tr("Source mismatch");
    if (!f.trackingValid || staleFrame(f))
        return tracking(f);
    return tr("Enabled");
}

void mocap_manager::refreshRelays()
{
    const auto &routes = service_->relays();
    const int filter = currentId(groups_);
    const auto query = relaySearch_->text().trimmed();
    auto title = [&](const auto &r) {
        return tr("%1%2 → %3   ·   %4")
            .arg(frameName(r.frameid), r.simulated ? tr(" (sim)") : QString(), r.Port_Name,
                 r.update_rate_hz ? tr("%1 Hz").arg(r.update_rate_hz) : tr("On arrival"));
    };
    auto subtitle = [&](const auto &r) {
        return tr("SYS %1 · COMP %2 · %3").arg(r.sysid).arg(int(r.compid)).arg(messageName(r.msg_option));
    };
    QList<int> ids;
    for (auto it = routes.cbegin(); it != routes.cend(); ++it)
        if ((filter < 0 || it->frameid == filter) &&
            (title(*it) + " " + subtitle(*it)).contains(query, Qt::CaseInsensitive))
            ids << it.key();
    syncRows(
        relays_, ids,
        [&](auto *item, int id) {
            const auto &r = routes[id];
            item->setText(title(r));
            item->setData(Qt::UserRole + 1, relayState(r));
            item->setData(Qt::UserRole + 2, subtitle(r));
            item->setCheckState(r.enabled ? Qt::Checked : Qt::Unchecked);
            item->setToolTip(title(r) + "\n" + subtitle(r) + "\n" + relayState(r));
        },
        !adding_);
    if (!adding_ && currentId(relays_, 0) != editing_)
        loadRelay(currentId(relays_, 0));
    bridgeSplit_->widget(2)->setVisible(editing_ || adding_);
    if (editing_ && relayTabs_->currentIndex() == 1) {
        const auto &r = routes[editing_];
        const auto f = snapshot_.frames.value(r.frameid);
        const bool present = f.sequence && f.simulated == r.simulated;
        const auto unavailable = QStringLiteral("—");
        relaySource_->setText(frameName(r.frameid) + (r.simulated ? tr(" · Simulated") : QString()));
        relayTracking_->setText(present ? tracking(f) : tr("Unavailable"));
        relayFrequency_->setText(present ? tr("%1 Hz").arg(frequency(f)) : unavailable);
        relayAge_->setText(present ? tr("%1 ms").arg(f.displayAgeMs) : unavailable);
        relayStatus_->setText(relayState(r));
        relayPort_->setText(r.Port_Name);
        relayPort_->setToolTip(r.Port_Name);
        relayPortState_->setText(ports_->is_enabled(r.Port_Name) ? tr("Open") : tr("Offline"));
        relaySystem_->setText(QString::number(r.sysid));
        relayComponent_->setText(QString::number(int(r.compid)));
        relayMessage_->setText(messageName(r.msg_option));
        relayRate_->setText(r.update_rate_hz ? tr("%1 Hz").arg(r.update_rate_hz) : tr("On arrival"));
    }
    if ((adding_ || editing_) && targetsDirty_)
        refreshTargets();
}

void mocap_manager::loadRelay(int id)
{
    editing_ = id;
    bridgeSplit_->widget(2)->setVisible(id || adding_);
    if (!id && !adding_)
        return;
    relayTabs_->setCurrentIndex(0);
    relayTabs_->setTabEnabled(1, id != 0);
    remove_->setVisible(id != 0);
    apply_->setText(id ? tr("Apply") : tr("Add and enable"));
    revert_->setText(id ? tr("Revert") : tr("Cancel"));
    relayHint_->clear();
    const auto r = service_->relays().value(id);
    const int frame = id ? r.frameid : currentId(groups_);
    const bool sim = id ? r.simulated : snapshot_.frames.value(frame).simulated;
    auto reset = [](QComboBox *box, const QString &requested) {
        QSignalBlocker block(box);
        box->clear();
        box->setProperty("selectedSource", requested);
    };
    reset(source_, frame < 0 ? QString() : frameName(frame) + (sim ? tr(" · Simulated") : QString()));
    reset(system_, id ? QString::number(r.sysid) : QString());
    reset(component_, id ? mavlink_enums::component_label(r.compid) : QString());
    reset(output_, id ? r.Port_Name : QString());
    message_->setCurrentIndex(r.msg_option);
    rate_->setValue(r.update_rate_hz);
    relayPriority_->setCurrentIndex(widget_helpers::Priority::index(static_cast<QThread::Priority>(r.priority)));
    refreshTargets();
}

void mocap_manager::refreshTargets()
{
    targetsDirty_ = false;
    QStringList frames, systems, components;
    for (const auto &f : std::as_const(snapshot_.frames))
        frames << frameName(f.id) + (f.simulated ? tr(" · Simulated") : QString());
    // Offline routes remain editable. Retain exactly their saved identities,
    // never an arbitrary substitute from the available devices.
    const auto saved = service_->relays().value(editing_);
    const auto savedFrame = frameName(saved.frameid) + (saved.simulated ? tr(" · Simulated") : QString());
    const bool offline = editing_ && !frames.contains(savedFrame);
    if (offline)
        frames << savedFrame;
    source_selection::sync_target(source_, frames);
    int row = 0;
    for (const auto &f : std::as_const(snapshot_.frames)) {
        source_->setItemData(row, f.id, Qt::UserRole);
        source_->setItemData(row++, f.simulated, Qt::UserRole + 1);
    }
    if (offline) {
        source_->setItemData(row, saved.frameid, Qt::UserRole);
        source_->setItemData(row, saved.simulated, Qt::UserRole + 1);
    }
    for (auto id : mavlink_->get_sysids())
        systems << QString::number(id);
    if (editing_)
        systems << QString::number(saved.sysid);
    source_selection::sync_target(system_, systems, QString::number(mavlink_->latest_target().system));
    const int sys = system_->currentText().toInt();
    const auto target = mavlink_->latest_target(sys);
    if (sys)
        for (auto id : mavlink_->get_compids(sys))
            components << mavlink_enums::component_label(id);
    if (editing_ && sys == saved.sysid)
        components << mavlink_enums::component_label(saved.compid);
    source_selection::sync_target(
        component_, components,
        mavlink_enums::component_label(static_cast<mavlink_enums::mavlink_component_id>(target.component)));
    QStringList outputs = ports_->get_names();
    if (editing_)
        outputs << saved.Port_Name;
    source_selection::sync_target(output_, outputs, target.port);
    updateApply();
}

void mocap_manager::updateApply()
{
    const bool ready = source_->currentIndex() >= 0 && system_->currentIndex() >= 0 &&
                       component_->currentIndex() >= 0 && output_->currentIndex() >= 0;
    apply_->setEnabled(ready);
    missingTarget_->setVisible(!ready);
}

void mocap_manager::applyRelay()
{
    if (!apply_->isEnabled())
        return;
    mocap_relay_settings r = service_->relays().value(editing_);
    r.frameid = source_->currentData().toInt();
    r.simulated = source_->currentData(Qt::UserRole + 1).toBool();
    r.sysid = system_->currentText().toUInt();
    if (!mavlink_enums::get_compid(r.compid, component_->currentText()))
        return;
    r.Port_Name = output_->currentText();
    r.msg_option = static_cast<mocap_relay_settings::mocap_relay_msg_opt>(message_->currentIndex());
    r.update_rate_hz = rate_->value();
    QThread::Priority priority = QThread::NormalPriority;
    widget_helpers::Priority::key2value(relayPriority_->currentText(), priority);
    r.priority = priority;
    const int id = service_->saveRelay(editing_, r);
    if (!id) {
        relayHint_->setText(tr("A relay already uses this frame, port, system and component."));
        return;
    }
    adding_ = false;
    if (currentId(groups_) >= 0 && currentId(groups_) != r.frameid)
        groups_->setCurrentRow(0);
    relaySearch_->clear();
    refreshRelays();
    for (int i = 0; i < relays_->count(); ++i)
        if (relays_->item(i)->data(Qt::UserRole).toInt() == id)
            relays_->setCurrentRow(i);
    loadRelay(id);
}
