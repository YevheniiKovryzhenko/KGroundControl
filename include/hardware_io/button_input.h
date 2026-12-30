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

#ifndef BUTTON_INPUT_H
#define BUTTON_INPUT_H

#include <QObject>
#include <QPointer>
#include <QSet>
#include <QLibrary>
#include <QTimer>

struct ButtonInput
{
    enum Kind { None, Keyboard, Mouse, Joystick, Hat } kind = None;
    quint32 device = 0; // SDL instance ID, never a device-list index.
    int button = 0;
    int direction = 0;
    QString label;
    bool operator==(const ButtonInput &other) const {
        return kind == other.kind && device == other.device && button == other.button && direction == other.direction;
    }
    bool valid() const { return kind != None; }
};
Q_DECLARE_METATYPE(ButtonInput)

// Shares physical input events, never action bindings. Consumers own their bindings.
class ButtonInputs : public QObject
{
    Q_OBJECT
public:
    static ButtonInputs *instance();
    bool beginCapture(QObject *owner);
    void endCapture(QObject *owner);
    bool capturing() const { return !captureOwner_.isNull(); }
    bool globalKeyboardAvailable() const;
signals:
    void pressed(const ButtonInput &input);
    void deviceRemoved(quint32 instanceId);
protected:
    bool eventFilter(QObject *object, QEvent *event) override;
private:
    explicit ButtonInputs(QObject *parent);
    ~ButtonInputs() override;
    void poll();
    QPointer<QObject> captureOwner_;
    QTimer timer_;
    QSet<int> keysDown_;
    QSet<quint32> devices_;
    unsigned mouseDown_ = 0;
    bool videoReady_ = false;
    QLibrary x11_;
    void *display_ = nullptr;
    using QueryKeymap = int (*)(void *, char *);
    using KeycodeToKeysym = unsigned long (*)(void *, unsigned char, int);
    QueryKeymap queryKeymap_ = nullptr;
    KeycodeToKeysym keycodeToKeysym_ = nullptr;
};

#endif
