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

#include "kgroundcontrol.h"
#include <QApplication>
#include "general/widget_helpers.h"
#include <QSettings>
#include <QFont>
#include <QToolTip>
#include <iostream>

int main(int argc, char *argv[])
{
    for (int i = 1; i < argc; ++i) {
        if (qstrcmp(argv[i], "--version") == 0) {
            std::cout << APP_VERSION << std::endl;
            return 0;
        }
    }
    QApplication a(argc, argv);

    // ensure QSettings reads from our application namespace even before we
    // create the main window.  without this the early check below always
    // returned the default value (true) because no organization/app name was
    // configured yet.
    QCoreApplication::setOrganizationName("YevheniiKovryzhenko");
    QCoreApplication::setOrganizationDomain("https://github.com/YevheniiKovryzhenko/KGroundControl");
    QCoreApplication::setApplicationName("KGroundControl");

    // if the user has simply downloaded and executed the ELF, move it into
    // the expected per-user bin directory before doing anything else.  the
    // helper will copy, launch the new copy, and terminate this process;
    // returning true signals that we should bail out immediately.
#ifdef Q_OS_LINUX
    {
        // if the user disabled auto-install behaviour we should skip the old
        // copy-and-relaunch logic entirely.  read the flag directly from
        // settings since nothing else has been initialised yet.
        QSettings appSettings;
        bool autoInstall = appSettings.value("kgroundcontrol/auto_install_on_startup", true).toBool();
        if (autoInstall && UpdateManager::installIfNotInUserBin()) {
            return 0;
        }
        else if (!autoInstall) {
            qDebug() << "[main] auto-install disabled in settings, launch proceeds without relocating binary";
        }
    }
#endif

    widget_helpers::PanelStyle::initializeAppearance();
    QSettings appSettings;
    QString fontFamily = appSettings.value("kgroundcontrol/font_family", QString("Ubuntu Sans")).toString();
    int fontSize = appSettings.value("kgroundcontrol/font_point_size", 11).toInt();
    a.setFont(QFont(fontFamily, fontSize));

    // Ensure tooltip font matches application font for consistent sizing
    QFont tipFont = a.font();
    tipFont.setPointSize(fontSize);
    QToolTip::setFont(tipFont);

    KGroundControl w;
    w.show();
    return a.exec();
}
