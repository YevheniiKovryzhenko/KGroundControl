/****************************************************************************
 *
 *    Copyright (C) 2025  Yevhenii Kovryzhenko. All rights reserved.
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

#include <QErrorMessage>
#include <QByteArray>
#include <QNetworkDatagram>
#include <QNetworkInterface>
#include "hardware_io/udp_port.h"
#include "logging/log_manager.h"

//#define DEBUG

UDP_Port::UDP_Port(QObject* parent, udp_settings* new_settings, size_t settings_size)
    : Generic_Port(parent)
{
    mutex = new QMutex();
    memcpy(&settings, (udp_settings*)new_settings, settings_size);
}

UDP_Port::~UDP_Port()
{
    if (Port != NULL && Port->isOpen())
    {
        disconnect(Port, &QUdpSocket::readyRead, this, &UDP_Port::read_port);
        Port->close();
    }
    delete mutex;
    delete Port;
}

void UDP_Port::save_settings(QSettings &qsettings)
{
    settings.save(qsettings);
}
void UDP_Port::load_settings(QSettings &qsettings)
{
    settings.load(qsettings);
}

bool UDP_Port::is_heartbeat_emited(void)
{
    mutex->lock();
    bool out = settings.emit_heartbeat;
    mutex->unlock();
    return out;
}

bool UDP_Port::toggle_heartbeat_emited(bool val)
{
    mutex->lock();
    bool res = val != settings.emit_heartbeat;
    if (res) settings.emit_heartbeat = val;
    mutex->unlock();
    return res;
}

// ------------------------------------------------------------------------------
//   Read from Port
// ------------------------------------------------------------------------------
void UDP_Port::read_port(void)
{
    while (Port && Port->hasPendingDatagrams()) {
        const QNetworkDatagram datagram = Port->receiveDatagram();
        if (!datagram.isValid()) break;
        QByteArray new_data = datagram.data();
        {
            QMutexLocker locker(mutex);
            bytearray.append(new_data);
        }
        emit ready_to_forward_new_data(new_data);
    }
}
// ------------------------------------------------------------------------------
//   Read from Internal Buffer and Parse MAVLINK message
// ------------------------------------------------------------------------------
bool UDP_Port::read_message(void* message, int mavlink_channel_)
{
    Q_UNUSED(mavlink_channel_);
    bool msgReceived = false;
    mavlink_status_t status{};

    mutex->lock();
    if (bytearray.size() > 0)
    {
        // --------------------------------------------------------------------------
        //   PARSE MESSAGE
        // --------------------------------------------------------------------------
        int i;
        for (i = 0; i < bytearray.size(); i++)
        {
            // the parsing
            msgReceived = static_cast<bool>(mavlink_frame_char_buffer(&parser_message_, &parser_status_, bytearray[i], static_cast<mavlink_message_t*>(message), &status) == MAVLINK_FRAMING_OK);
            if (msgReceived) break;
        }
        if (msgReceived) bytearray.remove(0, i + 1);
        else bytearray.clear();
    }
    lastStatus = status;
    mutex->unlock();

    if (msgReceived && status.packet_rx_drop_count > 0)
    {
        qDebug() << "ERROR: DROPPED " + QString::number(status.packet_rx_drop_count) + "PACKETS\n";
    }

    if (msgReceived)
    {
        log_manager::instance().log_incoming_message(logical_name(), *static_cast<mavlink_message_t*>(message));
    }

    // Done!
    return msgReceived;
}


// ------------------------------------------------------------------------------
//   Write to UDP
// ------------------------------------------------------------------------------
int UDP_Port::write_message(void* message)
{
    char buf[300];

    // Translate message to buffer
    unsigned len = mavlink_msg_to_send_buffer((uint8_t*)buf, static_cast<mavlink_message_t*>(message));

    // Write buffer to serial port, locks port while writing
    int bytesWritten = _write_port(buf,len);

    if (bytesWritten > 0)
    {
        log_manager::instance().log_outgoing_message(logical_name(), *static_cast<mavlink_message_t*>(message));
    }

    return bytesWritten;
}
int UDP_Port::write_to_port(QByteArray message)
{
    if (!property("active").toBool() || !Port || !Port->isOpen()) return -1;
    // Lock
    mutex->lock();

    // Write packet via UDP link
    int len = Port->write(message);

    // Unlock
    mutex->unlock();

    if (len > 0)
    {
        const int written_len = (len > message.size()) ? message.size() : len;
        log_manager::instance().log_outgoing_bytes(logical_name(), message.left(written_len));
    }

    return len;
}


// ------------------------------------------------------------------------------
//   Open UDP Port
// ------------------------------------------------------------------------------
char UDP_Port::start(void)
{
    exiting = false;
    bytearray.clear();
    parser_message_ = {};
    parser_status_ = {};

    // --------------------------------------------------------------------------
    //   SETUP PORT AND OPEN PORT
    // --------------------------------------------------------------------------

    if (!Port) {
        Port = new QUdpSocket(this);
        connect(Port, &QUdpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError error) {
            if (property("active").toBool() && error != QAbstractSocket::SocketTimeoutError &&
                error != QAbstractSocket::TemporaryError)
                emit connection_failed(Port->errorString(), property("generation").toULongLong());
        });
    }
    QHostAddress localAddress(settings.local_address.get_QString());
    const QHostAddress remoteAddress(settings.host_address.get_QString());
    // Keep the PX4 GCS listener distinct from QGC's loopback destination.
    if (localAddress == QHostAddress::AnyIPv4 && settings.local_port == 14550 && !remoteAddress.isLoopback()) {
        for (const auto &network : QNetworkInterface::allInterfaces()) {
            for (const auto &entry : network.addressEntries()) {
                if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol && entry.prefixLength() > 0 &&
                    remoteAddress.isInSubnet(entry.ip(), entry.prefixLength())) {
                    localAddress = entry.ip();
                    break;
                }
            }
            if (localAddress != QHostAddress::AnyIPv4) break;
        }
    }
    setProperty("boundAddress", localAddress.toString());
    if (!Port->bind(localAddress, settings.local_port,
                    QAbstractSocket::ShareAddress | QAbstractSocket::ReuseAddressHint))
    {
        setProperty("lastError", Port->errorString());
        return -1;
    }
    else
    {
        Port->connectToHost(QHostAddress(settings.host_address.get_QString()), settings.host_port);
        if (!Port->waitForConnected())
        {
            setProperty("lastError", Port->errorString());
            return -1;
        }
        Port->flush();
    }

    // --------------------------------------------------------------------------
    //   CONNECTED!
    // --------------------------------------------------------------------------
    lastStatus.packet_rx_drop_count = 0;
    connect(Port, &QUdpSocket::readyRead, this, &UDP_Port::read_port);
    return 0;

}


// ------------------------------------------------------------------------------
//   Close Serial Port
// ------------------------------------------------------------------------------
void UDP_Port::stop()
{
    if (Port && Port->isOpen())
    {
        disconnect(Port, &QUdpSocket::readyRead, this, &UDP_Port::read_port);
        Port->close();
    }
}


// ------------------------------------------------------------------------------
//   Write Port with Lock
// ------------------------------------------------------------------------------
int UDP_Port::_write_port(char *buf, unsigned len)
{

    // Lock
    mutex->lock();

    // Write packet via UDP link
    const int written = property("active").toBool() && Port && Port->isOpen() ? Port->write(buf, len) : -1;


    // Unlock
    mutex->unlock();


    return written;
}

QString UDP_Port::get_settings_QString(void)
{
    return settings.get_QString();
}
void UDP_Port::get_settings(void* input_settings)
{
    memcpy((udp_settings*)input_settings, &settings, sizeof(settings));
    return;
}
connection_type UDP_Port::get_type(void)
{
    return settings.type;
}
