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

#include "mocap/mocap_service.h"
#include "general/widget_helpers.h"
#include "general/stream_rate.h"
#include "hardware_io/connection_manager.h"
#include "plot/plot_signal_registry.h"
#include <QNetworkInterface>
#include <QTimer>
#include <QElapsedTimer>
#include <QtMath>

namespace
{
constexpr int expiryMs = 30000;

// Preserve the simulator's takeoff, radial transition, three laps and landing.
optitrack_message_t trajectory(const fake_mocap_settings &s, double elapsed)
{
    const double climb = qBound(3., s.period_s * 1.2, 5.);
    const double ramp = qBound(2., s.period_s * .8, 3.);
    const double laps = 3 * s.period_s;
    const double t = std::fmod(elapsed, 2 * (climb + ramp) + laps);
    const double circleStart = climb + ramp;
    const double circleEnd = circleStart + laps;
    const double landing = circleEnd + ramp;
    optitrack_message_t point{};
    point.id = s.frame_id;
    point.trackingValid = true;
    double yaw = M_PI_2;
    point.z = -1;
    if (t < climb)
        point.z = -t / climb;
    else if (t < circleStart) {
        point.x = s.radius_m * (t - climb) / ramp;
        yaw = 0;
    } else if (t < circleEnd) {
        const double angle = 2 * M_PI * (t - circleStart) / s.period_s;
        point.x = s.radius_m * std::cos(angle);
        point.y = s.radius_m * std::sin(angle);
        if (s.radius_m > 0)
            yaw += angle;
    } else if (t < landing) {
        point.x = s.radius_m * (1 - (t - circleEnd) / ramp);
        yaw = M_PI;
    } else
        point.z += (t - landing) / climb;
    point.qw = std::cos(yaw / 2);
    point.qz = std::sin(yaw / 2);
    return point;
}

QByteArray encodeFrame(const mocap_relay_settings &relay, const MocapFrame &data)
{
    thread_local mavlink_status_t txStatus{};
    mavlink_message_t msg{};
    switch (relay.msg_option) {
    case mocap_relay_settings::mavlink_odometry: {
        mavlink_odometry_t odo{};
        odo.time_usec = data.time_ms * 1000;
        odo.x = data.x;
        odo.y = data.y;
        odo.z = data.z;
        odo.q[0] = data.qw;
        odo.q[1] = data.qx;
        odo.q[2] = data.qy;
        odo.q[3] = data.qz;
        odo.frame_id = data.id;
        odo.quality = 100;

        mavlink_msg_odometry_encode_status(relay.sysid, relay.compid, &txStatus, &msg, &odo);
        break;
    }
    case mocap_relay_settings::mavlink_vision_position_estimate: {
        mavlink_vision_position_estimate_t vpe{};
        vpe.usec = data.time_ms * 1000;
        vpe.x = data.x;
        vpe.y = data.y;
        vpe.z = data.z;
        vpe.roll = data.roll;
        vpe.pitch = data.pitch;
        vpe.yaw = data.yaw;

        mavlink_msg_vision_position_estimate_encode_status(relay.sysid, relay.compid, &txStatus, &msg, &vpe);
        break;
    }
    }
    uint8_t bytes[MAVLINK_MAX_PACKET_LEN];
    const auto size = mavlink_msg_to_send_buffer(bytes, &msg);
    return QByteArray(reinterpret_cast<const char *>(bytes), size);
}

void plotSamples(const QVector<MocapFrame> &frames, const MocapSnapshot &view, bool diagnostics)
{
    auto &registry = PlotSignalRegistry::instance();
    const auto tags = registry.taggedIdsByPrefix("mocap/");
    if (tags.isEmpty())
        return;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    QMultiHash<int, QString> paths;
    for (const auto &tag : tags) {
        const int id = tag.section('/', 1, 1).toInt();
        const auto path = tag.section('/', 2);
        if (!diagnostics && path.startsWith("common/"))
            continue;
        if (path == "common/queue/bytes")
            registry.appendSample(tag, now * 1000000, view.bytes);
        else if (path == "common/queue/frames")
            registry.appendSample(tag, now * 1000000, view.queued);
        else if (path == "common/frame_age_ms") {
            if (view.frames.contains(id))
                registry.appendSample(tag, now * 1000000, now - view.frames[id].time_ms);
        } else
            paths.insert(id, tag);
    }
    for (const auto &buff : frames) {
        const auto t_ns = buff.time_ms * 1000000;
        const auto range = paths.equal_range(buff.id);
        for (auto it = range.first; it != range.second; ++it) {
            const auto &id = it.value();
            double value = 0;
            const QString path = id.section('/', 2);
            if (path == "time_ms")
                value = static_cast<double>(buff.time_ms);
            else if (path == "freq_hz")
                value = buff.freq_hz;
            else if (path == "trackingValid")
                value = buff.trackingValid ? 1.0 : 0.0;
            else if (path == "pos/x")
                value = buff.x;
            else if (path == "pos/y")
                value = buff.y;
            else if (path == "pos/z")
                value = buff.z;
            else if (path == "quat/qx")
                value = buff.qx;
            else if (path == "quat/qy")
                value = buff.qy;
            else if (path == "quat/qz")
                value = buff.qz;
            else if (path == "quat/qw")
                value = buff.qw;
            else if (path == "euler/roll")
                value = buff.roll; // radians
            else if (path == "euler/pitch")
                value = buff.pitch;
            else if (path == "euler/yaw")
                value = buff.yaw;
            else
                continue;
            registry.appendSample(id, t_ns, value);
        }
    }
}
} // namespace

void MocapStore::publish(const QVector<optitrack_message_t> &batch, mocap_rotation rotation, bool simulated)
{
    QMutexLocker lock(&mutex_);
    if (simulated && conflict_)
        return;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    for (const auto &raw : batch) {
        if (raw.id < 0)
            continue;
        auto &f = frames_[raw.id];
        // A real source always wins. Latch the collision until simulation is
        // explicitly reconfigured so a silent vehicle cannot become synthetic.
        if (f.sequence && f.simulated != simulated) {
            conflict_ = true;
            if (simulated)
                return;
        }
        static_cast<optitrack_message_t &>(f) = raw;
        if (rotation == YUP2NED) {
            f.y = raw.z;
            f.z = -raw.y;
            f.qy = raw.qz;
            f.qz = -raw.qy;
        } else if (rotation == ZUP2NED) {
            f.y = -raw.y;
            f.z = -raw.z;
            f.qy = -raw.qy;
            f.qz = -raw.qz;
        }
        mocap_optitrack::toEulerAngle(f, f.roll, f.pitch, f.yaw);
        f.time_ms = now;
        f.sequence = ++revision_;
        f.simulated = simulated;
        // Bound plotting memory even if a plot consumer falls behind.
        if (samples_.size() >= 16384)
            samples_.remove(0, 8192);
        samples_.append(f);
    }
    changed_.wakeAll();
}

void MocapStore::clearSource(bool simulated)
{
    QMutexLocker lock(&mutex_);
    frames_.removeIf([simulated](auto it) { return it.value().simulated == simulated; });
    if (simulated)
        conflict_ = false;
}

void MocapStore::collect(MocapSnapshot &view, QVector<MocapFrame> &samples)
{
    const auto cutoff = QDateTime::currentMSecsSinceEpoch() - expiryMs;
    QMutexLocker lock(&mutex_);
    frames_.removeIf([cutoff](auto it) { return it.value().time_ms < cutoff; });
    // A separate map lets the reader retain snapshots without making producers
    // detach a shared container on the next packet.
    for (const auto &frame : std::as_const(frames_))
        view.frames.insert(frame.id, frame);
    view.conflict = conflict_;
    samples.swap(samples_);
}

quint64 MocapStore::sequence(int id)
{
    QMutexLocker lock(&mutex_);
    return frames_.value(id).sequence;
}

void MocapStore::wake()
{
    QMutexLocker lock(&mutex_);
    changed_.wakeAll();
}

bool MocapStore::next(const mocap_relay_settings &s, quint64 &consumed, MocapFrame &frame, QDeadlineTimer deadline)
{
    QMutexLocker lock(&mutex_);
    while (!QThread::currentThread()->isInterruptionRequested()) {
        const auto latest = frames_.value(s.frameid);
        if (s.update_rate_hz ? deadline.hasExpired() : latest.sequence > consumed) {
            if (latest.sequence <= consumed)
                return false;
            consumed = latest.sequence;
            frame = latest;
            return frame.simulated == s.simulated && frame.trackingValid;
        }
        changed_.wait(&mutex_, deadline);
    }
    return false;
}

// A worker owns an immutable route. Replacing a route invalidates even writes
// still waiting in the port's I/O event queue.
class MocapRelay final : public QThread
{
    Q_OBJECT
public:
    MocapRelay(MocapStore &store, const mocap_relay_settings &settings, Generic_Port *port)
        : store_(store), settings_(settings), consumed_(store.sequence(settings.frameid))
    {
        connect(
            this, &MocapRelay::packet, port,
            [port, active = active_](const QByteArray &bytes) {
                if (*active && port->property("active").toBool())
                    port->write_to_port(bytes);
            },
            Qt::QueuedConnection);
        start(static_cast<Priority>(settings.priority));
    }
    ~MocapRelay() override
    {
        *active_ = false;
        requestInterruption();
        store_.wake();
        wait();
    }
signals:
    void packet(QByteArray bytes);

private:
    void run() override
    {
        using namespace std::chrono;
        const auto hz = settings_.update_rate_hz;
        const auto period = nanoseconds(1000000000LL / qMax(1u, hz));
        auto tick = steady_clock::now();
        while (!isInterruptionRequested()) {
            QDeadlineTimer deadline(QDeadlineTimer::Forever);
            if (hz) {
                tick += period;
                auto now = steady_clock::now();
                if (tick < now)
                    tick += period * (1 + (now - tick) / period);
                deadline.setDeadline(tick, Qt::PreciseTimer);
            }
            MocapFrame f{};
            if (store_.next(settings_, consumed_, f, deadline))
                emit packet(encodeFrame(settings_, f));
        }
    }
    MocapStore &store_;
    const mocap_relay_settings settings_;
    quint64 consumed_;
    std::shared_ptr<std::atomic_bool> active_ = std::make_shared<std::atomic_bool>(true);
};

MocapService::MocapService(connection_manager *ports, QObject *parent) : QObject(parent), ports_(ports)
{
    PlotSignalRegistry::instance();
    QSettings s;
    s.beginGroup("mocap_manager");
    network_.host_address = "127.0.0.1";
    network_.load(s);
    const int priorityIndex =
        s.value("connection/priority_index", widget_helpers::Priority::index(priority_)).toInt();
    widget_helpers::Priority::key2value(widget_helpers::Priority::keys.value(priorityIndex), priority_);
    fake_mocap_settings savedSimulation;
    savedSimulation.load(s);
    const int count = s.value("relay/count").toInt();
    for (int i = 0; i < count; ++i) {
        s.beginGroup(QString("relay/%1").arg(i));
        mocap_relay_settings relay;
        if (relay.load(s))
            relays_.insert(nextId_++, relay);
        s.endGroup();
    }
    connect(ports_, &connection_manager::port_names_updated, this, &MocapService::syncPorts);
    connect(ports_, &connection_manager::port_renamed, this,
            [this](quint64, const QString &oldName, const QString &name) {
                for (auto &r : relays_)
                    if (r.Port_Name == oldName)
                        r.Port_Name = name;
                persistRelays();
                emit relaysChanged();
            });
    metrics_.reset(QThread::create([this] { sampleMetrics(); }));
    metrics_->start();
    syncPorts();
    if (s.value("connection/was_open", false).toBool())
        open(network_, priority_);
    if (savedSimulation.enabled)
        simulate(savedSimulation);
    else
        simulation_ = savedSimulation;
}

MocapService::~MocapService()
{
    // Application exit preserves enabled routes and the source restart policy.
    qDeleteAll(workers_);
    if (simulator_) {
        simulator_->requestInterruption();
        simulator_->wait();
    }
    receiver_.requestInterruption();
    receiver_.quit();
    receiver_.wait();
    metrics_->requestInterruption();
    metrics_->wait();
}

bool MocapService::open(const mocap_settings &settings, QThread::Priority priority)
{
    if (listening())
        return false;
    error_.clear();
    const auto family = settings.use_ipv6 ? QAbstractSocket::IPv6Protocol : QAbstractSocket::IPv4Protocol;
    const QHostAddress group(settings.multicast_address);
    QNetworkInterface iface;
    if (!group.isMulticast() || group.protocol() != family ||
        QHostAddress(settings.local_address).protocol() != family ||
        QHostAddress(settings.host_address).protocol() != family || !settings.local_port ||
        !mocap_optitrack::get_network_interface(iface, settings.host_address)) {
        error_ = tr("Check the multicast group, interface address, local address and port.");
        return false;
    }
    auto input = std::make_unique<mocap_optitrack>();
    if (!input->create_optitrack_data_socket(iface, settings.local_address, settings.local_port,
                                             settings.multicast_address)) {
        error_ = tr("Could not bind the socket or join the multicast group on %1.").arg(iface.name());
        return false;
    }
    network_ = settings;
    priority_ = priority;
    auto *source = input.release();
    connect(source, &mocap_optitrack::data_available, source, [this, source, rotation = settings.data_rotation] {
        QVector<optitrack_message_t> batch;
        while (!receiver_.isInterruptionRequested() && source->read_message(batch)) {
            lastPacket_ = QDateTime::currentMSecsSinceEpoch();
            store_.publish(batch, rotation, false);
            batch.clear();
        }
    });
    auto *timer = new QTimer(source);
    connect(timer, &QTimer::timeout, source, [this, source] {
        int bytes, frames;
        source->get_backlog(bytes, frames);
        bytes_ = bytes;
        queued_ = frames;
    });
    connect(&receiver_, &QThread::started, timer, [timer] { timer->start(33); });
    connect(&receiver_, &QThread::finished, source, &QObject::deleteLater);
    source->moveToThread(&receiver_);
    receiver_.start(priority);
    QSettings s;
    s.beginGroup("mocap_manager");
    network_.save(s);
    s.beginGroup("connection");
    s.setValue("priority_index", widget_helpers::Priority::index(priority));
    s.setValue("was_open", true);
    return true;
}

void MocapService::closeSocket()
{
    receiver_.requestInterruption();
    receiver_.quit();
    receiver_.wait();
    bytes_ = queued_ = 0;
    lastPacket_ = 0;
    store_.clearSource(false);
    error_.clear();
    QSettings().setValue("mocap_manager/connection/was_open", false);
}

bool MocapService::simulate(const fake_mocap_settings &s)
{
    if (s.enabled && (!std::isfinite(s.period_s) || !std::isfinite(s.radius_m) || s.period_s <= .01 ||
                      s.radius_m < 0 || s.frame_id < 0))
        return false;
    if (simulator_) {
        simulator_->requestInterruption();
        simulator_->wait();
        simulator_.reset();
    }
    store_.clearSource(true);
    simulation_ = s;
    if (s.enabled) {
        simulator_.reset(QThread::create([this, s] {
            QElapsedTimer elapsed;
            elapsed.start();
            StreamClock clock;
            while (!QThread::currentThread()->isInterruptionRequested()) {
                store_.publish({trajectory(s, elapsed.elapsed() / 1000.)}, NONE, true);
                clock.wait(60);
            }
        }));
        simulator_->start();
    }
    QSettings saved;
    saved.beginGroup("mocap_manager");
    simulation_.save(saved);
    return true;
}

namespace
{
// Owned by the metrics worker, outside the acquisition lock. Sample age at
// a steady cadence so changing the display refresh rate cannot bias it.
struct FrameTiming
{
    StreamRate rate;
    QVector<qint64> arrivals;
    bool simulated = false;
    double meanAge = 0;
    qint64 sampledAt = 0, displayedAt = 0, displayAge = 0;

    void record(MocapFrame &frame)
    {
        const auto t = frame.time_ms;
        if (simulated != frame.simulated ||
            (!arrivals.isEmpty() && (t < arrivals.last() || t - arrivals.last() > 1000)))
            *this = {};
        simulated = frame.simulated;
        if (arrivals.size() >= 512)
            arrivals.removeFirst();
        arrivals.append(t);
        frame.freq_hz = rate.update(arrivals, t);
    }

    void update(MocapFrame &frame, qint64 now)
    {
        frame.freq_hz = rate.update(arrivals, now);
        const auto age = qMax<qint64>(0, now - frame.time_ms);
        // A delayed stream must immediately show its increasing actual age.
        const double delayLimit = frame.freq_hz > 0 ? qBound(100.0, 3000.0 / frame.freq_hz, 1000.0) : 100.0;
        if (age > delayLimit) {
            frame.displayAgeMs = age;
            sampledAt = 0;
            return;
        }
        const auto elapsed = now - sampledAt;
        if (!sampledAt || elapsed < 0) {
            meanAge = age;
            displayedAt = 0;
        } else {
            meanAge += -std::expm1(-elapsed / 750.0) * (age - meanAge);
        }
        sampledAt = now;
        if (!displayedAt || (now - displayedAt >= 500 && std::abs(meanAge - displayAge) >= 1.0)) {
            displayAge = qRound64(meanAge);
            displayedAt = now;
        }
        frame.displayAgeMs = displayAge;
    }
};
} // namespace

void MocapService::sampleMetrics()
{
    StreamClock clock;
    QVector<MocapFrame> samples;
    QHash<int, FrameTiming> timings;
    unsigned tick = 0;
    while (!QThread::currentThread()->isInterruptionRequested()) {
        MocapSnapshot view;
        samples.clear();
        store_.collect(view, samples);
        for (auto &sample : samples)
            timings[sample.id].record(sample);
        timings.removeIf([&view](auto it) { return !view.frames.contains(it.key()); });
        const auto now = QDateTime::currentMSecsSinceEpoch();
        for (auto &frame : view.frames)
            timings[frame.id].update(frame, now);
        view.bytes = bytes_;
        view.queued = queued_;
        view.lastPacket = lastPacket_;
        {
            QMutexLocker lock(&snapshotMutex_);
            snapshot_ = view;
        }
        // The display can request up to 120 Hz. Keep diagnostic plots at
        // 30 Hz and retain every captured sample between display snapshots.
        const bool idle = view.frames.isEmpty() && samples.isEmpty();
        const bool diagnostics = idle || (tick++ % 4) == 0;
        if (!samples.isEmpty() || diagnostics)
            plotSamples(samples, view, diagnostics);
        clock.wait(idle ? 30 : 120);
    }
}

MocapSnapshot MocapService::snapshot() const
{
    QMutexLocker lock(&snapshotMutex_);
    return snapshot_;
}

void MocapService::syncPorts()
{
    for (auto it = relays_.cbegin(); it != relays_.cend(); ++it) {
        const auto &r = it.value();
        Generic_Port *port = nullptr;
        if (!r.enabled || !ports_->is_enabled(r.Port_Name) || !ports_->get_port(r.Port_Name, &port))
            stopRelay(it.key());
        else if (!workers_.contains(it.key()))
            workers_.insert(it.key(), new MocapRelay(store_, r, port));
    }
    emit relaysChanged();
}

void MocapService::persistRelays() const
{
    QSettings s;
    s.beginGroup("mocap_manager/relay");
    s.remove("");
    s.setValue("count", relays_.size());
    int index = 0;
    for (const auto &r : relays_) {
        s.beginGroup(QString::number(index++));
        r.save(s);
        s.endGroup();
    }
}

void MocapService::stopRelay(int id)
{
    delete workers_.take(id);
}

int MocapService::saveRelay(int id, const mocap_relay_settings &s)
{
    if ((id && !relays_.contains(id)) || s.frameid < 0 || !s.sysid || s.Port_Name.isEmpty() ||
        s.update_rate_hz > 1000)
        return 0;
    for (auto it = relays_.cbegin(); it != relays_.cend(); ++it)
        if (it.key() != id && it->frameid == s.frameid && it->Port_Name == s.Port_Name && it->sysid == s.sysid &&
            it->compid == s.compid)
            return 0;
    if (!id)
        id = nextId_++;
    stopRelay(id);
    relays_[id] = s;
    persistRelays();
    syncPorts();
    return id;
}

void MocapService::removeRelay(int id)
{
    stopRelay(id);
    relays_.remove(id);
    persistRelays();
    emit relaysChanged();
}

void MocapService::setEnabled(int id, bool enabled)
{
    if (!relays_.contains(id))
        return;
    relays_[id].enabled = enabled;
    persistRelays();
    syncPorts();
}

void MocapService::stopAll()
{
    for (auto &r : relays_)
        r.enabled = false;
    persistRelays();
    syncPorts();
    closeSocket();
    auto sim = simulation_;
    sim.enabled = false;
    simulate(sim);
}

#include "mocap_service.moc"
