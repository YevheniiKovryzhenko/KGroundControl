#ifndef ACTIVE_COMMAND_BUTTON_H
#define ACTIVE_COMMAND_BUTTON_H

#include <QPushButton>
#include <QPalette>
#include <QStyle>

inline void set_command_button_active(QPushButton *button, bool active)
{
    if (!button->property("telemetryStyleInitialized").toBool()) {
        button->setMinimumHeight(button->sizeHint().height());
        button->setProperty("telemetryStyleInitialized", true);
    }
    const QString color = button->window()->palette().color(QPalette::Window).lightness() > 128
        ? QStringLiteral("#a93232") : QStringLiteral("#e17878");
    const QString style = QStringLiteral("QPushButton[telemetryActive=\"true\"] { border: 2px solid %1; border-radius: 4px; font-weight: 600; background-color: palette(button); color: palette(button-text); }").arg(color);
    if (button->styleSheet() != style) button->setStyleSheet(style);
    if (button->property("telemetryActive").isValid() && button->property("telemetryActive").toBool() == active) return;
    button->setProperty("telemetryActive", active);
    button->style()->unpolish(button);
    button->style()->polish(button);
    button->update();
}

#endif
