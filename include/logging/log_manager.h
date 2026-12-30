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

#pragma once

#include <QByteArray>
#include <QHash>
#include <QMutex>
#include <QString>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>

#define MAVLINK_USE_MESSAGE_INFO
#include "all/mavlink.h"
#include "general/settings.h"

class log_manager {
public:
    enum class io_direction : uint8_t {
        incoming = 0,
        outgoing = 1
    };

    static log_manager& instance();

    static QString default_log_directory();

    void apply_settings(const kgroundcontrol_settings& settings);

    // Log one fully parsed inbound MAVLink message.
    void log_incoming_message(const QString& port_name, const mavlink_message_t& message);

    // Log one fully parsed outbound MAVLink message.
    void log_outgoing_message(const QString& port_name, const mavlink_message_t& message);

    // Log outbound raw bytes (used by write_to_port); parser reassembles MAVLink frames.
    void log_outgoing_bytes(const QString& port_name, const QByteArray& bytes);

    void shutdown();

    struct packet_record {
        uint64_t timestamp_us = 0;
        uint8_t direction_value = static_cast<uint8_t>(io_direction::incoming);
        QString port_name;
        QString topic_name;
        QByteArray raw_bytes;
        mavlink_message_t message{};
    };

private:
    log_manager();
    ~log_manager();

    log_manager(const log_manager&) = delete;
    log_manager& operator=(const log_manager&) = delete;

    static packet_record make_record(io_direction dir, const QString& port_name, const mavlink_message_t& message);
    void enqueue_record(packet_record&& record);

    void writer_loop();

    std::atomic_bool enabled_fast_{false};

    std::mutex state_mutex_;
    std::condition_variable state_cv_;
    std::deque<packet_record> queue_;
    size_t queued_bytes_ = 0;
    size_t dropped_ = 0;

    bool stop_requested_ = false;
    bool config_dirty_ = true;
    bool rotate_requested_ = false;
    bool enabled_config_ = false;
    QString directory_;

    std::thread writer_thread_;
};
