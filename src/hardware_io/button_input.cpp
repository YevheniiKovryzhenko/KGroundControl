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

#include "hardware_io/button_input.h"
#include "hardware_io/joystick.h"
#include <QApplication>
#include <QKeyEvent>
#include <QKeySequence>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

ButtonInputs *ButtonInputs::instance()
{
    static QPointer<ButtonInputs> inputs;
    if (!inputs) inputs = new ButtonInputs(QJoysticks::getInstance());
    return inputs;
}

ButtonInputs::ButtonInputs(QObject *parent) : QObject(parent)
{
    qRegisterMetaType<ButtonInput>();
    videoReady_ = SDL_InitSubSystem(SDL_INIT_VIDEO);
#ifdef Q_OS_LINUX
    // X11 exposes global key state. Wayland deliberately restricts this API.
    if (QApplication::platformName() == "xcb") {
        x11_.setFileNameAndVersion("X11", 6);
        using OpenDisplay = void *(*)(const char *);
        const auto open = reinterpret_cast<OpenDisplay>(x11_.resolve("XOpenDisplay"));
        queryKeymap_ = reinterpret_cast<QueryKeymap>(x11_.resolve("XQueryKeymap"));
        keycodeToKeysym_ = reinterpret_cast<KeycodeToKeysym>(x11_.resolve("XKeycodeToKeysym"));
        if (open && queryKeymap_ && keycodeToKeysym_) display_ = open(nullptr);
    }
#endif
    qApp->installEventFilter(this);
    auto *joysticks = QJoysticks::getInstance()->sdlJoysticks();
    connect(joysticks, &SDL_Joysticks::buttonEvent, this, [this](const QJoystickButtonEvent &event) {
        if (!event.joystick || !event.pressed) return;
        emit pressed({ButtonInput::Joystick, event.joystick->instanceID, event.button, 0,
            QString("%1 [%2] button %3").arg(event.joystick->name).arg(event.joystick->instanceID).arg(event.button + 1)});
    });
    connect(joysticks, &SDL_Joysticks::POVEvent, this, [this](const QJoystickPOVEvent &event) {
        if (!event.joystick || event.angle < 0) return;
        emit pressed({ButtonInput::Hat, event.joystick->instanceID, event.pov, event.angle,
            QString("%1 [%2] hat %3 at %4 degrees").arg(event.joystick->name).arg(event.joystick->instanceID).arg(event.pov + 1).arg(event.angle)});
    });
    poll(); // Seed held states so opening a window never triggers an existing press.
    timer_.setInterval(10);
    timer_.setTimerType(Qt::PreciseTimer);
    connect(&timer_, &QTimer::timeout, this, &ButtonInputs::poll);
    timer_.start();
}

ButtonInputs::~ButtonInputs()
{
    if (display_) {
        using CloseDisplay = int (*)(void *);
        if (const auto close = reinterpret_cast<CloseDisplay>(x11_.resolve("XCloseDisplay"))) close(display_);
    }
    if (videoReady_) SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

bool ButtonInputs::globalKeyboardAvailable() const
{
#ifdef Q_OS_WIN
    return true;
#else
    return display_ != nullptr;
#endif
}

bool ButtonInputs::beginCapture(QObject *owner)
{
    if (captureOwner_ && captureOwner_ != owner) return false;
    captureOwner_ = owner;
    return true;
}

void ButtonInputs::endCapture(QObject *owner)
{
    if (captureOwner_ == owner) captureOwner_.clear();
}

bool ButtonInputs::eventFilter(QObject *, QEvent *event)
{
    // Preserve application-wide keyboard bindings on desktops without a global API.
    if (!globalKeyboardAvailable() && (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease)) {
        const auto *key = static_cast<QKeyEvent *>(event);
        if (key->isAutoRepeat()) return false;
        if (event->type() == QEvent::KeyPress) {
            if (!keysDown_.contains(key->key())) {
                keysDown_.insert(key->key());
                emit pressed({ButtonInput::Keyboard, 0, key->key(), 0, QKeySequence(key->key()).toString()});
            }
        } else keysDown_.remove(key->key());
    }
    if (!globalKeyboardAvailable() && event->type() == QEvent::ApplicationDeactivate) keysDown_.clear();
    return false;
}

void ButtonInputs::poll()
{
    QSet<int> down;
#ifdef Q_OS_WIN
    for (int key = VK_BACK; key <= 0xFE; ++key) {
        if (key == VK_SHIFT || key == VK_CONTROL || key == VK_MENU || key == 0xFF) continue;
        if (!(GetAsyncKeyState(key) & 0x8000)) continue;
        down.insert(key);
        if (keysDown_.contains(key)) continue;
        WCHAR text[128] = {};
        const UINT scan = MapVirtualKeyW(key, MAPVK_VK_TO_VSC_EX);
        LONG flags = static_cast<LONG>((scan & 0xFF) << 16);
        if (scan & 0xFF00) flags |= 1 << 24;
        GetKeyNameTextW(flags, text, 128);
        const QString name = QString::fromWCharArray(text);
        emit pressed({ButtonInput::Keyboard, 0, key, 0, name.isEmpty() ? QString("Key %1").arg(key) : name});
    }
    keysDown_ = down;
#else
    if (display_) {
        char state[32] = {};
        queryKeymap_(display_, state);
        for (int key = 8; key < 256; ++key) {
            if (!(static_cast<unsigned char>(state[key / 8]) & (1 << (key % 8)))) continue;
            down.insert(key);
            if (keysDown_.contains(key)) continue;
            const auto symbol = keycodeToKeysym_(display_, static_cast<unsigned char>(key), 0);
            using KeysymToString = char *(*)(unsigned long);
            const auto nameFor = reinterpret_cast<KeysymToString>(x11_.resolve("XKeysymToString"));
            const char *name = nameFor ? nameFor(symbol) : nullptr;
            emit pressed({ButtonInput::Keyboard, 0, key, 0, name ? QString::fromLatin1(name) : QString("Key %1").arg(key)});
        }
        keysDown_ = down;
    }
#endif
    if (videoReady_) {
        const unsigned mouse = SDL_GetGlobalMouseState(nullptr, nullptr);
        for (int button = 1; button <= 5; ++button)
            if ((mouse & SDL_BUTTON_MASK(button)) && !(mouseDown_ & SDL_BUTTON_MASK(button)))
                emit pressed({ButtonInput::Mouse, 0, button, 0, QString("Mouse button %1").arg(button)});
        mouseDown_ = mouse;
    }

    QSet<quint32> devices;
    // Use SDL instance identities so unplug/reorder cannot target another controller.
    for (auto *device : QJoysticks::getInstance()->inputDevices()) {
        SDL_Joystick *joystick = SDL_GetJoystickFromID(device->instanceID);
        if (!joystick || !SDL_JoystickConnected(joystick)) continue;
        devices.insert(device->instanceID);
    }
    for (auto id : devices_) if (!devices.contains(id)) emit deviceRemoved(id);
    devices_ = devices;
}
