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

#include <QMetaEnum>
#include <QPointer>
#include <QSet>
#include <QSplitter>
#include <functional>
#include <QStringList>
#include <QThread>

class QStackedWidget;
class QToolButton;
class QTabBar;
class QTabWidget;
class QPainter;
class QStyleOptionViewItem;
class QComboBox;
class QTreeWidget;
class QListWidget;
class QPushButton;

namespace enum_helpers {
template <typename T>
QString value2key(T value)
{
    return QMetaEnum::fromType<T>().valueToKey(value);
}

template <typename T>
bool key2value(const QString &key, T &value)
{
    bool ok = false;
    const int result = QMetaEnum::fromType<T>().keyToValue(key.toLatin1().constData(), &ok);
    if (ok) value = static_cast<T>(result);
    return ok;
}

template <typename T>
QStringList get_all_keys_list()
{
    const auto meta = QMetaEnum::fromType<T>();
    QStringList keys;
    keys.reserve(meta.keyCount());
    for (int i = 0; i < meta.keyCount(); ++i) keys.append(QString::fromLatin1(meta.key(i)));
    return keys;
}

template <typename T>
QList<T> get_all_vals_list()
{
    const auto meta = QMetaEnum::fromType<T>();
    QList<T> values;
    values.reserve(meta.keyCount());
    for (int i = 0; i < meta.keyCount(); ++i) values.append(static_cast<T>(meta.value(i)));
    return values;
}
} // namespace enum_helpers

namespace widget_helpers {
// Shared panel conventions for Designer widgets and runtime views alike.
class PanelStyle final
{
public:
    static void initializeAppearance();
    static void bindAppearance(QComboBox *selector);
    enum class List { Groups, Data, Connections };
    static void list(QListWidget *view, List kind);
    static void paintDataRow(QPainter *painter, const QStyleOptionViewItem &option);
    static void tabs(QTabWidget *pages);
    enum class Tree { Browser, Inputs, Fields, Embedded };
    static void tree(QTreeWidget *view, Tree kind);
    static void tabs(QTabBar *bar);
};

// A navigation entry owns one docked view. Detaching moves the live widget,
// so plots, selections and unsaved editor state travel with it.
class PanelWorkspace final : public QSplitter
{
public:
    enum class Policy { Attached, Unique, Multiple };
    using Factory = std::function<QWidget *()>;

    explicit PanelWorkspace(QStackedWidget *pages);
    ~PanelWorkspace() override;
    void addPanel(const QString &title, Policy policy, Factory create);
    void addPage(const QString &title, Policy policy, QWidget *page);
    void start();
    void closeViews();

private:
    struct Entry {
        Policy policy;
        Factory create;
        QPointer<QWidget> view;
        QPointer<QToolButton> detach;
    };
    void select(int row);
    void detachCurrent();

    QListWidget *navigation_;
    QStackedWidget *pages_;
    QList<Entry> entries_;
    QSet<QWidget *> windows_;
    int previous_ = -1;
    int current_ = -1;
    bool closing_ = false;
};

namespace Priority {
extern const QStringList keys;
bool key2value(const QString &key, QThread::Priority &value);
QString value2key(QThread::Priority value);
int index(QThread::Priority value);
}

void installConnectionRows(QListWidget *list, bool showStatus = true);
void setCommandButtonActive(QPushButton *button, bool active);
} // namespace widget_helpers
