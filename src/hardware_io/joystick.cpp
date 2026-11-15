#include <QSaveFile>
#include <cmath>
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

#include "hardware_io/joystick.h"
#include "mavlink_communication/remote_control_manager.h"

#include <QDebug>
#include <QFile>
#include <QTimer>
#include <QErrorMessage>
#include <QSettings>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QFile>
#include <QDir>

SDL_Joysticks::SDL_Joysticks(QObject *parent)
    : QObject(parent)
{
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    // Initialize SDL joystick subsystem; keep audio/haptic subsystems available.
    if (SDL_Init(SDL_INIT_JOYSTICK | SDL_INIT_HAPTIC | SDL_INIT_AUDIO) != 0)
    {
        qWarning() << "Cannot initialize SDL:" << SDL_GetError();
    }

    // Register any already-connected joysticks so the GUI can query them.
    int num = SDL_NumJoysticks();
    for (int i = 0; i < num; ++i)
        getJoystick(i);

    // Start the periodic update loop which polls SDL events.
    QTimer::singleShot(10, Qt::PreciseTimer, this, SLOT(update()));
}

SDL_Joysticks::~SDL_Joysticks()
{
    freeDevices(); // no-op if already called from QJoysticks::~QJoysticks()
    SDL_Quit();
}

void SDL_Joysticks::freeDevices()
{
    // Close any open SDL joystick handles first.
    for (auto it = m_joysticks.constBegin(); it != m_joysticks.constEnd(); ++it) {
        SDL_Joystick *js = SDL_JoystickFromInstanceID(it.key());
        if (js)
            SDL_JoystickClose(js);
    }
    // Free C++ wrapper objects and clear the map (idempotent).
    qDeleteAll(m_joysticks);
    m_joysticks.clear();
}

QMap<int, QJoystickDevice *> SDL_Joysticks::joysticks()
{
    return m_joysticks;
}

void SDL_Joysticks::rumble(const QJoystickRumble &request)
{
    Q_UNUSED(request);
}

void SDL_Joysticks::update()
{
    SDL_Event sdl_event;
    while (SDL_PollEvent(&sdl_event))
    {
        /* Only handle raw joystick events: device add/remove, axis, button, hat */
        switch (sdl_event.type)
        {
        case SDL_JOYDEVICEADDED:
            // New physical device connected; initialize it.
            configureJoystick(&sdl_event);
            break;
        case SDL_JOYDEVICEREMOVED: {
            // Device removed: close SDL handle and remove from our registry.
            SDL_Joystick *js = SDL_JoystickFromInstanceID(sdl_event.jdevice.which);
            if (js)
                SDL_JoystickClose(js);

            if (m_joysticks.contains(sdl_event.jdevice.which))
            {
                delete m_joysticks[sdl_event.jdevice.which];
                m_joysticks.remove(sdl_event.jdevice.which);
                emit countChanged();
            }
        }
            break;
        case SDL_JOYAXISMOTION:
            // Forward axis movement
            if (m_joysticks.contains(sdl_event.jaxis.which)) emit axisEvent(getAxisEvent(&sdl_event));
            break;
        case SDL_JOYBUTTONUP:
        case SDL_JOYBUTTONDOWN:
            // Forward button events
            if (m_joysticks.contains(sdl_event.jbutton.which)) emit buttonEvent(getButtonEvent(&sdl_event));
            break;
        case SDL_JOYHATMOTION:
            // Forward POV (hat) changes
            if (m_joysticks.contains(sdl_event.jhat.which)) emit POVEvent(getPOVEvent(&sdl_event));
            break;
        default:
            break;
        }
    }

    QTimer::singleShot(10, Qt::PreciseTimer, this, SLOT(update()));
}

void SDL_Joysticks::configureJoystick(const SDL_Event *event)
{
    // Initialize the raw SDL_Joystick referenced by the add event and register it
    getJoystick(event->jdevice.which);
    emit countChanged();
}
/**
 * Returns the josytick device registered with the given \a id.
 * If no joystick with the given \a id is found, then the function will warn
 * the user through the console.
 */
QJoystickDevice *SDL_Joysticks::getJoystick(int id)
{
    SDL_Joystick *sdl_joystick = SDL_JoystickOpen(id);
    if (!sdl_joystick)
    {
        qWarning() << Q_FUNC_INFO << "Cannot find joystick with id:" << id;
        return Q_NULLPTR;
    }

    // Deduplicate: SDL_Init queues SDL_JOYDEVICEADDED for every already-connected
    // device, which causes configureJoystick() → getJoystick() to be called again
    // for devices the constructor already registered manually. Without this check
    // the old QJoystickDevice is silently overwritten in m_joysticks and leaked.
    SDL_JoystickID instanceID = SDL_JoystickInstanceID(sdl_joystick);
    if (m_joysticks.contains(instanceID))
    {
        // Release the redundant handle SDL reference-counted for this second open.
        SDL_JoystickClose(sdl_joystick);
        return m_joysticks[instanceID];
    }

    QJoystickDevice *joystick = new QJoystickDevice;
    joystick->id = id;
    joystick->instanceID = instanceID;
    joystick->blacklisted = false;
    joystick->name = SDL_JoystickName(sdl_joystick);

        /* Build a stable hardware identifier using SDL GUID and optional vendor/product */
        char guid_str[64] = {0};
        SDL_JoystickGUID guid = SDL_JoystickGetGUID(sdl_joystick);
        SDL_JoystickGetGUIDString(guid, guid_str, sizeof(guid_str));
        QString hwid = QString("%1|%2").arg(joystick->name).arg(QString::fromUtf8(guid_str));

    #if SDL_VERSION_ATLEAST(2,0,10)
        /* Include vendor/product when available to improve device uniqueness */
        uint16_t vendor = SDL_JoystickGetVendor(sdl_joystick);
        uint16_t product = SDL_JoystickGetProduct(sdl_joystick);
        hwid += QString("|%1:%2").arg(vendor, 0, 16).arg(product, 0, 16);
    #endif

    #if SDL_VERSION_ATLEAST(2,0,14)
        /* newer SDL can provide a hardware serial string; use it to distinguish
           units of the same make/model which otherwise share the same GUID */
        const char *serial = SDL_JoystickGetSerial(sdl_joystick);
        if (serial && serial[0])
            hwid += QString("|serial:%1").arg(QString::fromUtf8(serial));
    #endif

        joystick->hardwareId = hwid;

        /* Get joystick properties */
        int povs = SDL_JoystickNumHats(sdl_joystick);
        int axes = SDL_JoystickNumAxes(sdl_joystick);
        int buttons = SDL_JoystickNumButtons(sdl_joystick);

        /* Initialize POVs */
        for (int i = 0; i < povs; ++i)
        {
            joystick->povs.append(0);
            joystick->povRole.append(-1);
        }

        /* Initialize axes */
        for (int i = 0; i < axes; ++i)
            joystick->axes.append(0);

        /* Initialize buttons */
        for (int i = 0; i < buttons; ++i)
            joystick->buttons.append(false);

        // Register by instance ID so events match the device
        m_joysticks[joystick->instanceID] = joystick;

    return joystick;
}

static QString hardwareKey(const QString &hardwareId)
{
    QByteArray sha = QCryptographicHash::hash(hardwareId.toUtf8(), QCryptographicHash::Sha1);
    return QString::fromUtf8(sha.toHex());
}

void QJoysticks::saveCalibration(const QString &hardwareId)
{
    if (hardwareId.isEmpty()) return;

    // find device
    QJoystickDevice *dev = nullptr;
    for (QJoystickDevice *d : m_devices)
        if (d->hardwareId == hardwareId) { dev = d; break; }
    if (!dev) return;

    QSettings s;
    QString group = "Joysticks/" + hardwareKey(hardwareId);
    s.beginGroup(group);
    s.setValue("hardwareId", hardwareId);
    s.setValue("name", dev->name);

    // Resolve the meta enum for conversion
    QMetaEnum metaEnum = QMetaEnum::fromType<remote_control::channel::enums::role>();

    s.beginGroup("axes");
    for (int i = 0; i < dev->axes.count(); ++i)
    {
        s.beginGroup(QString::number(i));
        if (i < dev->axisCalibration.count())
        {
            const CalibrationEntry &c = dev->axisCalibration.at(i);
            s.setValue("raw_min", c.raw_min);
            s.setValue("raw_center", c.raw_center);
            s.setValue("raw_max", c.raw_max);
            s.setValue("deadzone", c.deadzone);
            s.setValue("scale", c.scale);
            s.setValue("invert", c.invert);
            s.setValue("updated", c.updated.toMSecsSinceEpoch());
            s.setValue("version", c.version);
            
            // Output settings
            s.setValue("output_min", c.output_min);
            s.setValue("output_max", c.output_max);
            s.setValue("output_deadzone", c.output_deadzone);

            // Dynamic string conversion for axis mapped_role
            const char* key = metaEnum.valueToKey(c.mapped_role);
            QString roleStr = key ? QString::fromUtf8(key) : QStringLiteral("UNUSED");
            s.setValue("mapped_role", roleStr);
        }
        s.endGroup();
    }
    s.endGroup();

    s.beginGroup("buttons");
    for (int i = 0; i < dev->buttons.count(); ++i)
    {
        s.beginGroup(QString::number(i));
        if (i < dev->buttonRole.count()) 
        {
            // Dynamic string conversion for button role
            const char* key = metaEnum.valueToKey(dev->buttonRole.at(i));
            QString roleStr = key ? QString::fromUtf8(key) : QStringLiteral("UNUSED");
            s.setValue("role", roleStr);
        }
        if (i < dev->buttonCalibration.count())
        {
            const ButtonCalibrationEntry &bc = dev->buttonCalibration.at(i);
            s.setValue("output_min",      bc.output_min);
            s.setValue("output_max",      bc.output_max);
            s.setValue("mode",            bc.mode);
            s.setValue("cyclic_step",     bc.cyclic_step);
            s.setValue("cyclic_initial",  bc.cyclic_initial);
        }
        s.endGroup();
    }
    s.endGroup();

    s.beginGroup("povs");
    // store role assignment for each hat in the same order as the device
    for (int i = 0; i < dev->povs.count(); ++i)
    {
        s.beginGroup(QString::number(i));
        if (i < dev->povRole.count()) 
        {
            // Dynamic string conversion for POV role
            const char* key = metaEnum.valueToKey(dev->povRole.at(i));
            QString roleStr = key ? QString::fromUtf8(key) : QStringLiteral("UNUSED");
            s.setValue("role", roleStr);
        }
        s.endGroup();
    }
    s.endGroup();

    s.endGroup();
}

void QJoysticks::loadCalibration(const QString &hardwareId)
{
    if (hardwareId.isEmpty()) return;

    // find device in m_devices
    QJoystickDevice *dev = nullptr;
    for (QJoystickDevice *d : m_devices)
        if (d->hardwareId == hardwareId) { dev = d; break; }
    if (!dev) return;

    QSettings s;
    QString group = "Joysticks/" + hardwareKey(hardwareId);
    s.beginGroup(group);
    if (!s.contains("hardwareId")) { s.endGroup(); return; }

    // Resolve the meta enum for string-to-enum conversions
    QMetaEnum metaEnum = QMetaEnum::fromType<remote_control::channel::enums::role>();

    // Helper lambda to strictly parse text-based string keys
    auto parseRoleValue = [&metaEnum](const QVariant &var, int defaultValue) -> int {
        if (!var.isValid()) return defaultValue;
        
        QString roleStr = var.toString();
        if (roleStr.isEmpty()) return defaultValue;

        // Standard lookup for modern string keys (e.g., "ARM", "TERMINATE")
        int enumVal = metaEnum.keyToValue(roleStr.toUtf8().constData());
        if (enumVal == -1) {
            return static_cast<int>(remote_control::channel::enums::UNUSED); // Safe fallback for unparseable elements
        }
        return enumVal;
    };

    s.beginGroup("axes");
    dev->axisCalibration.clear();
    for (int i = 0; i < dev->axes.count(); ++i)
    {
        s.beginGroup(QString::number(i));
        CalibrationEntry c;
        c.raw_min = s.value("raw_min", c.raw_min).toDouble();
        c.raw_center = s.value("raw_center", c.raw_center).toDouble();
        c.raw_max = s.value("raw_max", c.raw_max).toDouble();
        c.deadzone = s.value("deadzone", c.deadzone).toDouble();
        c.scale = s.value("scale", c.scale).toDouble();
        c.invert = s.value("invert", c.invert).toBool();
        
        // Strictly parse the string role name
        c.mapped_role = parseRoleValue(s.value("mapped_role"), c.mapped_role);
        
        qint64 ms = s.value("updated", 0).toLongLong();
        if (ms) c.updated = QDateTime::fromMSecsSinceEpoch(ms);
        c.version = s.value("version", c.version).toInt();
        
        // Output settings
        c.output_min = s.value("output_min", 1000.0).toDouble();
        c.output_max = s.value("output_max", 2000.0).toDouble();
        c.output_deadzone = s.value("output_deadzone", 0.0).toDouble();
        dev->axisCalibration.append(c);
        s.endGroup();
    }
    s.endGroup();

    s.beginGroup("buttons");
    dev->buttonRole.clear();
    dev->buttonCalibration.clear();
    for (int i = 0; i < dev->buttons.count(); ++i)
    {
        s.beginGroup(QString::number(i));
        
        // Strictly parse the button role string name
        int role = parseRoleValue(s.value("role"), -1);
        dev->buttonRole.append(role);
        
        ButtonCalibrationEntry bc;
        bc.output_min     = s.value("output_min",     bc.output_min).toDouble();
        bc.output_max     = s.value("output_max",     bc.output_max).toDouble();
        bc.mode           = s.value("mode",           bc.mode).toInt();
        bc.cyclic_step    = s.value("cyclic_step",    bc.cyclic_step).toDouble();
        bc.cyclic_initial = s.value("cyclic_initial", bc.cyclic_initial).toDouble();
        dev->buttonCalibration.append(bc);
        s.endGroup();
    }
    s.endGroup();

    s.beginGroup("povs");
    dev->povRole.clear();
    for (int i = 0; i < dev->povs.count(); ++i)
    {
        s.beginGroup(QString::number(i));
        
        // Strictly parse the POV role string name
        int role = parseRoleValue(s.value("role"), -1);
        dev->povRole.append(role);
        s.endGroup();
    }
    s.endGroup();

    s.endGroup();
}

CalibrationEntry QJoysticks::calibrationForAxis(const QString &hardwareId, int axis) const
{
    for (QJoystickDevice *d : m_devices)
    {
        if (d->hardwareId == hardwareId)
        {
            if (axis >= 0 && axis < d->axisCalibration.count()) return d->axisCalibration.at(axis);
            break;
        }
    }
    return CalibrationEntry();
}

int QJoysticks::roleForButton(const QString &hardwareId, int button) const
{
    for (QJoystickDevice *d : m_devices)
    {
        if (d->hardwareId == hardwareId)
        {
            if (button >= 0 && button < d->buttonRole.count()) return d->buttonRole.at(button);
            break;
        }
    }
    return -1;
}

bool QJoysticks::exportCalibration(const QString &hardwareId, const QString &path) const
{
    if (hardwareId.isEmpty() || path.isEmpty()) return false;
    QJoystickDevice *dev = nullptr;
    for (QJoystickDevice *d : m_devices) if (d->hardwareId == hardwareId) { dev = d; break; }
    if (!dev) return false;

    QJsonObject root;
    root["hardwareId"] = dev->hardwareId;
    root["name"] = dev->name;

    // Resolve the meta enum for integer-to-string conversion
    QMetaEnum metaEnum = QMetaEnum::fromType<remote_control::channel::enums::role>();

    QJsonArray axesArr;
    for (int i = 0; i < dev->axisCalibration.count(); ++i)
    {
        const CalibrationEntry &c = dev->axisCalibration.at(i);
        QJsonObject o;
        o["raw_min"] = c.raw_min;
        o["raw_center"] = c.raw_center;
        o["raw_max"] = c.raw_max;
        o["deadzone"] = c.deadzone;
        o["scale"] = c.scale;
        o["invert"] = c.invert;
        o["output_min"] = c.output_min;
        o["output_max"] = c.output_max;
        o["output_deadzone"] = c.output_deadzone;
        o["updated"] = static_cast<qint64>(c.updated.toMSecsSinceEpoch());
        o["version"] = c.version;

        // Dynamic string conversion for axis role
        const char* key = metaEnum.valueToKey(c.mapped_role);
        o["mapped_role"] = key ? QString::fromUtf8(key) : QStringLiteral("UNUSED");

        axesArr.append(o);
    }
    root["axes"] = axesArr;

    QJsonArray btnArr;
    for (int i = 0; i < dev->buttonRole.count(); ++i)
    {
        QJsonObject o;

        // Dynamic string conversion for button role
        const char* key = metaEnum.valueToKey(dev->buttonRole.at(i));
        o["role"] = key ? QString::fromUtf8(key) : QStringLiteral("UNUSED");

        if (i < dev->buttonCalibration.count())
        {
            const auto &bc = dev->buttonCalibration.at(i);
            o["output_min"]     = bc.output_min;
            o["output_max"]     = bc.output_max;
            o["mode"]           = bc.mode;
            o["cyclic_step"]    = bc.cyclic_step;
            o["cyclic_initial"] = bc.cyclic_initial;
        }
        btnArr.append(o);
    }
    root["buttons"] = btnArr;

    QJsonArray povs;
    for(int role:dev->povRole) {const char *key=metaEnum.valueToKey(role);QJsonObject hat;hat["role"]=key?QString::fromLatin1(key):QString("UNUSED");povs.append(hat);}
    root["povs"]=povs;
    QJsonDocument doc(root);
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    const QByteArray data=doc.toJson(QJsonDocument::Indented);
    return f.write(data)==data.size() && f.commit();
}

bool QJoysticks::importCalibrationToHardware(const QString &path, const QString &hardwareId)
{
    if (path.isEmpty() || hardwareId.isEmpty()) return false;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return false;
    if(f.size()>4*1024*1024)return false;
    QByteArray data = f.readAll();
    f.close();
    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(data, &err);
    if (err.error != QJsonParseError::NoError) return false;
    if (!doc.isObject()) return false;
    QJsonObject root = doc.object();

    if(!root.contains("axes") || !root.value("axes").isArray() || !root.value("buttons").isArray())return false;
    if(root.value("axes").toArray().size()>128 || root.value("buttons").toArray().size()>512 || root.value("povs").toArray().size()>64)return false;
    for(const auto value:root.value("axes").toArray()) {
        if(!value.isObject())return false;const auto axis=value.toObject();
        for(const auto &key:{"raw_min","raw_center","raw_max","deadzone","scale"})if(!axis.value(key).isDouble() || !std::isfinite(axis.value(key).toDouble()))return false;
        const double lo=axis.value("raw_min").toDouble(),center=axis.value("raw_center").toDouble(),hi=axis.value("raw_max").toDouble();
        if(!(lo<hi) || center<lo || center>hi || axis.value("deadzone").toDouble()<0)return false;
        for(const auto &key:{"output_min","output_max","output_deadzone"})if(axis.contains(key) && (!axis.value(key).isDouble() || !std::isfinite(axis.value(key).toDouble())))return false;
    }
    for(const auto value:root.value("buttons").toArray()) {
        if(!value.isObject())return false;const auto button=value.toObject();
        for(const auto &key:{"output_min","output_max","cyclic_step","cyclic_initial"})if(button.contains(key) && (!button.value(key).isDouble() || !std::isfinite(button.value(key).toDouble())))return false;
        if(button.value("mode").toInt()<0 || button.value("mode").toInt()>2)return false;
    }
    QString group = "Joysticks/" + hardwareKey(hardwareId);
    QSettings s;
    s.beginGroup(group);
    s.remove("axes");s.remove("buttons");s.remove("povs");
    s.setValue("hardwareId", hardwareId);
    s.setValue("name", root.value("name").toString());

    // Resolve the meta enum for string validation
    QMetaEnum metaEnum = QMetaEnum::fromType<remote_control::channel::enums::role>();

    // Helper lambda to strictly enforce string-only validation
    auto parseJsonRole = [&metaEnum](const QJsonValue &val) -> QString {
        QString roleStr = val.toString();
        if(val.isDouble()) {const char *key=metaEnum.valueToKey(val.toInt(-1));if(key)roleStr=QString::fromLatin1(key);}
        if (roleStr.isEmpty()) return QStringLiteral("UNUSED");

        // Verify the string key maps to a registered runtime enum variant
        int enumVal = metaEnum.keyToValue(roleStr.toUtf8().constData());
        if (enumVal == -1) {
            return QStringLiteral("UNUSED"); 
        }
        return roleStr;
    };

    QJsonArray axesArr = root.value("axes").toArray();
    s.beginGroup("axes");
    for (int i = 0; i < axesArr.size(); ++i)
    {
        s.beginGroup(QString::number(i));
        QJsonObject o = axesArr.at(i).toObject();
        s.setValue("raw_min", o.value("raw_min").toDouble());
        s.setValue("raw_center", o.value("raw_center").toDouble());
        s.setValue("raw_max", o.value("raw_max").toDouble());
        s.setValue("deadzone", o.value("deadzone").toDouble());
        s.setValue("scale", o.value("scale").toDouble());
        s.setValue("invert", o.value("invert").toBool());
        s.setValue("output_min",o.value("output_min").toDouble(1000.0));
        s.setValue("output_max",o.value("output_max").toDouble(2000.0));
        s.setValue("output_deadzone",o.value("output_deadzone").toDouble(0.0));
        s.setValue("updated", o.value("updated").toVariant());
        s.setValue("version", o.value("version").toInt());

        // Strictly import and store the verified string key name
        s.setValue("mapped_role", parseJsonRole(o.value("mapped_role")));
        s.endGroup();
    }
    s.endGroup();

    QJsonArray btnArr = root.value("buttons").toArray();
    s.beginGroup("buttons");
    for (int i = 0; i < btnArr.size(); ++i)
    {
        s.beginGroup(QString::number(i));
        QJsonObject o = btnArr.at(i).toObject();
        s.setValue("output_min",     o.value("output_min").toDouble(0.0));
        s.setValue("output_max",     o.value("output_max").toDouble(1.0));
        s.setValue("mode",           o.value("mode").toInt(0));
        s.setValue("cyclic_step",    o.value("cyclic_step").toDouble(1.0));
        s.setValue("cyclic_initial", o.value("cyclic_initial").toDouble(0.0));

        // Strictly import and store the verified string key name
        s.setValue("role", parseJsonRole(o.value("role")));
        s.endGroup();
    }
    s.endGroup();

    QJsonArray povArr = root.value("povs").toArray();
    s.beginGroup("povs");
    for (int i = 0; i < povArr.size(); ++i)
    {
        s.beginGroup(QString::number(i));
        QJsonObject o = povArr.at(i).toObject();
        s.setValue("role", parseJsonRole(o.value("role")));
        s.endGroup();
    }
    s.endGroup();

    s.endGroup();
    s.sync();return s.status()==QSettings::NoError;
}


void QJoysticks::clearAllCalibrations()
{
    QSettings s;
    s.beginGroup("Joysticks");
    s.remove("");
    s.endGroup();

    for (QJoystickDevice *d : m_devices)
    {
        d->axisCalibration.clear();
        d->buttonRole.clear();
    }
}

QJoystickPOVEvent SDL_Joysticks::getPOVEvent(const SDL_Event *sdl_event)
{
    QJoystickPOVEvent event{};

    if (!m_joysticks.contains(sdl_event->jhat.which))
        return event;

    event.pov = sdl_event->jhat.hat;
    event.joystick = m_joysticks[sdl_event->jhat.which];

    /* Translate SDL hat enumeration into an angle in degrees (or -1 for neutral) */
    switch (sdl_event->jhat.value)
    {
    case SDL_HAT_RIGHTUP:
        event.angle = 45;
        break;
    case SDL_HAT_RIGHTDOWN:
        event.angle = 135;
        break;
    case SDL_HAT_LEFTDOWN:
        event.angle = 225;
        break;
    case SDL_HAT_LEFTUP:
        event.angle = 315;
        break;
    case SDL_HAT_UP:
        event.angle = 0;
        break;
    case SDL_HAT_RIGHT:
        event.angle = 90;
        break;
    case SDL_HAT_DOWN:
        event.angle = 180;
        break;
    case SDL_HAT_LEFT:
        event.angle = 270;
        break;
    default:
        event.angle = -1;
        break;
    }

    return event;
}

QJoystickAxisEvent SDL_Joysticks::getAxisEvent(const SDL_Event *sdl_event)
{
    QJoystickAxisEvent event{};

    if (sdl_event->type != SDL_JOYAXISMOTION)
        return event;

    if (!m_joysticks.contains(sdl_event->jaxis.which))
        return event;

    event.axis = sdl_event->jaxis.axis;
    event.value = static_cast<qreal>(sdl_event->jaxis.value) / 32767.0;
    event.joystick = m_joysticks[sdl_event->jaxis.which];

    return event;
}

QJoystickButtonEvent SDL_Joysticks::getButtonEvent(const SDL_Event *sdl_event)
{
    QJoystickButtonEvent event{};

    if ((sdl_event->type != SDL_JOYBUTTONDOWN) && (sdl_event->type != SDL_JOYBUTTONUP))
        return event;

    if (!m_joysticks.contains(sdl_event->jbutton.which))
        return event;

    event.button = sdl_event->jbutton.button;
    event.pressed = sdl_event->jbutton.state == SDL_PRESSED;
    event.joystick = m_joysticks[sdl_event->jbutton.which];
    if (event.button < event.joystick->buttons.count())
        event.joystick->buttons[event.button] = event.pressed;

    return event;
}




QJoysticks::QJoysticks()
{
    /* Initialize input methods */
    m_sdlJoysticks = new SDL_Joysticks(this);
    // m_virtualJoystick = new VirtualJoystick(this);

    /* Configure SDL joysticks */
    connect(sdlJoysticks(), &SDL_Joysticks::POVEvent, this, &QJoysticks::POVEvent);
    connect(sdlJoysticks(), &SDL_Joysticks::axisEvent, this, &QJoysticks::axisEvent);
    connect(sdlJoysticks(), &SDL_Joysticks::buttonEvent, this, &QJoysticks::buttonEvent);
    connect(sdlJoysticks(), &SDL_Joysticks::countChanged, this, &QJoysticks::updateInterfaces);

    /* Configure virtual joysticks */
    // connect(virtualJoystick(), &VirtualJoystick::povEvent, this, &QJoysticks::POVEvent);
    // connect(virtualJoystick(), &VirtualJoystick::axisEvent, this, &QJoysticks::axisEvent);
    // connect(virtualJoystick(), &VirtualJoystick::buttonEvent, this, &QJoysticks::buttonEvent);
    // connect(virtualJoystick(), &VirtualJoystick::enabledChanged, this, &QJoysticks::updateInterfaces);

    /* React to own signals to create QML signals */
    connect(this, &QJoysticks::POVEvent, this, &QJoysticks::onPOVEvent);
    connect(this, &QJoysticks::axisEvent, this, &QJoysticks::onAxisEvent);
    connect(this, &QJoysticks::buttonEvent, this, &QJoysticks::onButtonEvent);

    /* Configure the settings */
    m_sortJoyticks = 0;
    m_settings = new QSettings();
    m_settings->beginGroup("Blacklisted Joysticks");
}

QJoysticks::~QJoysticks()
{
    // Eagerly free all QJoystickDevice objects before Qt's parent-child
    // cleanup machinery runs. m_devices holds non-owning pointers to the
    // same objects — clear it first so nothing holds dangling pointers.
    m_devices.clear();
    if (m_sdlJoysticks)
        m_sdlJoysticks->freeDevices();
    delete m_settings;
    delete m_sdlJoysticks;
}

// File-scope pointer shared by getInstance() and destroyInstance().
static QJoysticks *s_qjoysticks_instance = nullptr;

/**
 * Returns the one and only instance of this class.
 */
QJoysticks *QJoysticks::getInstance()
{
    if (!s_qjoysticks_instance)
        s_qjoysticks_instance = new QJoysticks();
    return s_qjoysticks_instance;
}

/**
 * Explicitly destroys the singleton and releases all SDL and Qt resources.
 * Must only be called once the background thread that uses QJoysticks has
 * finished (i.e. after remote_control::manager::wait() returns).
 */
void QJoysticks::destroyInstance()
{
    delete s_qjoysticks_instance;
    s_qjoysticks_instance = nullptr;
}

/**
 * Returns the number of joysticks that are attached to the computer and/or
 * registered with the \c QJoysticks system.
 *
 * \note This count also includes the virtual joystick (if its enabled)
 */
int QJoysticks::count() const
{
    return inputDevices().count();
}

/**
 * Returns the number of joysticks that are not blacklisted.
 * This can be considered the "effective" number of joysticks.
 */
int QJoysticks::nonBlacklistedCount()
{
    int cnt = count();

    for (int i = 0; i < count(); ++i)
        if (isBlacklisted(i))
            --cnt;

    return cnt;
}

double QJoysticks::getAxis(const int index, const int axis)
{
    if (joystickExists(index))
        return getInputDevice(index)->axes.at(axis);

    return 0;
}

/**
 * Returns the button value for the given joystick \a index and \a button ID
 */
bool QJoysticks::getButton(const int index, const int button)
{
    if (joystickExists(index))
        return getInputDevice(index)->buttons.at(button);

    return false;
}

/**
 * Returns the number of axes that the joystick at the given \a index has.
 */
int QJoysticks::getNumAxes(const int index)
{
    if (joystickExists(index))
        return getInputDevice(index)->axes.count();

    return -1;
}

/**
 * Returns the number of POVs that the joystick at the given \a index has.
 */
int QJoysticks::getNumPOVs(const int index)
{
    if (joystickExists(index))
        return getInputDevice(index)->povs.count();

    return -1;
}

/**
 * Returns the number of buttons that the joystick at the given \a index has.
 */
int QJoysticks::getNumButtons(const int index)
{
    if (joystickExists(index))
        return getInputDevice(index)->buttons.count();

    return -1;
}

// deviceNames() and getPOV() are defined inline in the header to ensure
// moc and the linker see them, so no out-of-line definitions are needed here.

/**
 * Returns \c true if the joystick at the given \a index is blacklisted.
 */
bool QJoysticks::isBlacklisted(const int index)
{
    if (joystickExists(index))
        return inputDevices().at(index)->blacklisted;

    return true;
}

/**
 * Returns \c true if the joystick at the given \a index is valid, otherwise,
 * the function returns \c false and warns the user through the console.
 */
bool QJoysticks::joystickExists(const int index)
{
    return (index >= 0) && (count() > index);
}

/**
 * Returns the name of the given joystick
 */
QString QJoysticks::getName(const int index)
{
    if (joystickExists(index))
        return m_devices.at(index)->name;

    return "Invalid Joystick";
}

/**
 * Returns a pointer to the SDL joysticks system.
 * This can be used if you need to get more information regarding the joysticks
 * registered and managed with SDL.
 */
SDL_Joysticks *QJoysticks::sdlJoysticks() const
{
    return m_sdlJoysticks;
}

// /**
//  * Returns a pointer to the virtual joystick system.
//  * This can be used if you need to get more information regarding the virtual
//  * joystick or want to change its properties directly.
//  *
//  * \note You can also change the properties of the virtual joysticks using the
//  *       functions of the \c QJoysticks system class
//  */
// VirtualJoystick *QJoysticks::virtualJoystick() const
// {
//     return m_virtualJoystick;
// }

/**
 * If \a sort is set to true, then the device list will put all blacklisted
 * joysticks at the end of the list
 */
void QJoysticks::setSortJoysticksByBlacklistState(bool sort)
{
    if (m_sortJoyticks != sort)
    {
        m_sortJoyticks = sort;
        updateInterfaces();
    }
}

/**
 * Blacklists or whitelists the joystick at the given \a index.
 *
 * \note This function does not have effect if the given joystick does not exist
 * \note Once the joystick is blacklisted, the joystick list will be updated
 */
void QJoysticks::setBlacklisted(const int index, bool blacklisted)
{
    Q_ASSERT(joystickExists(index));

    /* Netrualize the joystick */
    if (blacklisted)
    {
        for (int i = 0; i < getNumAxes(index); ++i)
            emit axisChanged(index, i, 0);

        for (int i = 0; i < getNumButtons(index); ++i)
            emit buttonChanged(index, i, false);

        for (int i = 0; i < getNumPOVs(index); ++i)
            emit povChanged(index, i, 0);
    }

    /* See if blacklist value was actually changed */
    bool changed = m_devices.at(index)->blacklisted != blacklisted;

    /* Save settings */
    m_devices.at(index)->blacklisted = blacklisted;
    m_settings->setValue(getName(index), blacklisted);

    /* Re-scan joysticks if blacklist value has changed */
    if (changed)
        updateInterfaces();
}

/**
 * 'Rescans' for new/removed joysticks and registers them again.
 */
void QJoysticks::updateInterfaces()
{
    m_devices.clear();

    /* Put blacklisted joysticks at the bottom of the list */
    if (m_sortJoyticks)
    {
        /* Register non-blacklisted SDL joysticks */
        foreach (QJoystickDevice *joystick, sdlJoysticks()->joysticks())
        {
            joystick->blacklisted = m_settings->value(joystick->name, false).toBool();
            if (!joystick->blacklisted)
                addInputDevice(joystick);
        }

        /* Register the virtual joystick (if its not blacklisted) */
        // if (virtualJoystick()->joystickEnabled())
        // {
        //     QJoystickDevice *joystick = virtualJoystick()->joystick();
        //     joystick->blacklisted = m_settings->value(joystick->name, false).toBool();

        //     if (!joystick->blacklisted)
        //     {
        //         addInputDevice(joystick);
        //         virtualJoystick()->setJoystickID(inputDevices().count() - 1);
        //     }
        // }

        /* Register blacklisted SDL joysticks */
        foreach (QJoystickDevice *joystick, sdlJoysticks()->joysticks())
        {
            joystick->blacklisted = m_settings->value(joystick->name, false).toBool();
            if (joystick->blacklisted)
                addInputDevice(joystick);
        }

        /* Register the virtual joystick (if its blacklisted) */
        // if (virtualJoystick()->joystickEnabled())
        // {
        //     QJoystickDevice *joystick = virtualJoystick()->joystick();
        //     joystick->blacklisted = m_settings->value(joystick->name, false).toBool();

        //     if (joystick->blacklisted)
        //     {
        //         addInputDevice(joystick);
        //         virtualJoystick()->setJoystickID(inputDevices().count() - 1);
        //     }
        // }
    }

    /* Sort normally */
    else
    {
        /* Register SDL joysticks */
        foreach (QJoystickDevice *joystick, sdlJoysticks()->joysticks())
        {
            addInputDevice(joystick);
            joystick->blacklisted = m_settings->value(joystick->name, false).toBool();
        }

        /* Register virtual joystick */
        // if (virtualJoystick()->joystickEnabled())
        // {
        //     QJoystickDevice *joystick = virtualJoystick()->joystick();
        //     joystick->blacklisted = m_settings->value(joystick->name, false).toBool();

        //     addInputDevice(joystick);
        //     virtualJoystick()->setJoystickID(inputDevices().count() - 1);
        // }
    }

    emit countChanged();
}

// /**
//  * Changes the axis value range of the virtual joystick.
//  *
//  * Take into account that maximum axis values supported by the \c QJoysticks
//  * system is from \c -1 to \c 1.
//  */
// void QJoysticks::setVirtualJoystickRange(qreal range)
// {
//     virtualJoystick()->setAxisRange(range);
// }

// /**
//  * Enables or disables the virtual joystick
//  */
// void QJoysticks::setVirtualJoystickEnabled(bool enabled)
// {
//     virtualJoystick()->setJoystickEnabled(enabled);
// }

// void QJoysticks::setVirtualJoystickAxisSensibility(qreal sensibility)
// {
//     virtualJoystick()->setAxisSensibility(sensibility);
// }

/**
 * Removes all the registered joysticks and emits appropriate signals.
 */
void QJoysticks::resetJoysticks()
{
    m_devices.clear();
    emit countChanged();
}

/**
 * Registers the given \a device to the \c QJoysticks system
 */
void QJoysticks::addInputDevice(QJoystickDevice *device)
{
    Q_ASSERT(device);
    m_devices.append(device);
}

/**
 * Configures the QML-friendly signal based on the information given by the
 * \a event data and updates the joystick values
 */
void QJoysticks::onPOVEvent(const QJoystickPOVEvent &e)
{
    if (e.joystick == nullptr)
        return;

    if (!isBlacklisted(e.joystick->id))
    {
        if (e.pov < getInputDevice(e.joystick->id)->povs.count())
        {
            getInputDevice(e.joystick->id)->povs[e.pov] = e.angle;
            emit povChanged(e.joystick->id, e.pov, e.angle);
        }
    }
}

/**
 * Configures the QML-friendly signal based on the information given by the
 * \a event data and updates the joystick values
 */
void QJoysticks::onAxisEvent(const QJoystickAxisEvent &e)
{
    if (e.joystick == nullptr)
        return;

    // diagnostics: report every raw axis event
    // qDebug() << "[QJoysticks] axisEvent" << e.joystick->id << "axis" << e.axis << "value" << e.value;

    if (!isBlacklisted(e.joystick->id))
    {
        if (e.axis < getInputDevice(e.joystick->id)->axes.count())
        {
            getInputDevice(e.joystick->id)->axes[e.axis] = e.value;
            emit axisChanged(e.joystick->id, e.axis, e.value);
        }
    }
}

/**
 * Configures the QML-friendly signal based on the information given by the
 * \a event data and updates the joystick values
 */
void QJoysticks::onButtonEvent(const QJoystickButtonEvent &e)
{
    if (e.joystick == nullptr)
        return;

    // diagnostics: report every raw button event
    // qDebug() << "[QJoysticks] buttonEvent" << e.joystick->id << "button" << e.button << "pressed" << e.pressed;

    if (!isBlacklisted(e.joystick->id))
    {
        if (e.button < getInputDevice(e.joystick->id)->buttons.count())
        {
            getInputDevice(e.joystick->id)->buttons[e.button] = e.pressed;
            emit buttonChanged(e.joystick->id, e.button, e.pressed);
        }
    }
}
