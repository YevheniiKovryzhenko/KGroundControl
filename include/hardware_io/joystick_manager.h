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

#ifndef JOYSTICK_MANAGER_H
#define JOYSTICK_MANAGER_H

#include "mavlink_communication/source_selection.h"
#include <QWidget>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QGridLayout>
#include <QToolButton>
#include <QPushButton>
#include <QHash>
// struct for relay configuration attached to each joystick mapping
#include <QProgressBar>
#include <QCheckBox>
#include <QPainter>
#include <QPointer>
#include <QSplitter>
#include <QLabel>
#include <QLineEdit>
#include <QTreeWidgetItem>
#include <QString>
#include <QFormLayout>

#include "hardware_io/joystick.h"
#include "mavlink_communication/remote_control_manager.h"


class CollapsibleGroup : public QWidget {
    Q_OBJECT
public:
    explicit CollapsibleGroup(QWidget* parent = nullptr);

    void setTitle(const QString& title);
    void setContentLayout(QLayout* layout);
    void setCollapsed(bool collapsed);
    bool isCollapsed() const { return collapsed_; }

signals:
    void collapsedChanged(bool collapsed);

protected:
    bool eventFilter(QObject* obj, QEvent* ev) override;
    void paintEvent(QPaintEvent* ev) override;
    void changeEvent(QEvent* ev) override;

private slots:
    void toggle();

private:
    QFrame*       headerFrame_   = nullptr;  // entire header band (styled container)
    QHBoxLayout*  headerLayout_  = nullptr;
    QToolButton*  arrowButton_   = nullptr;  // arrow indicator, mouse-transparent
    QLabel*       titleLabel_    = nullptr;
    QWidget*      contentWidget_ = nullptr;
    bool          collapsed_     = true;
    void updateArrow();
    void applyContentPalette();
};


// simple widget to display a POV hat direction
class POVIndicator : public QWidget
{
    Q_OBJECT
public:
    explicit POVIndicator(QWidget *parent, int joystick, int pov);
    void setAngle(int deg);

    remote_control::channel::pov::joystick::manager* pov = nullptr;
    int joystickId;
    int povIndex;

protected:
    void paintEvent(QPaintEvent *event) override;
private:
    int angle = -1; // degrees; -1 means undefined
};

class JoystickAxisBar : public QProgressBar
{
    Q_OBJECT
public:
    JoystickAxisBar(QWidget* parent, remote_control::channel::axis::joystick::manager* mgr, int joystick, int axis)
        : QProgressBar(parent), joystick(mgr), joystickId(joystick), axisId(axis)
    {
        setRange(1000, 2000);
        setTextVisible(true);
        setFormat("%v");
        setFocusPolicy(Qt::FocusPolicy::NoFocus);
    }
    remote_control::channel::axis::joystick::manager* joystick;
    int joystickId;
    int axisId;
};

class JoystickButton : public QCheckBox
{
    Q_OBJECT
public:
    JoystickButton(QWidget* parent, remote_control::channel::button::joystick::manager* mgr, int joystick, int button)
        : QCheckBox(parent), button(mgr), joystickId(joystick), buttonId(button) {}
    remote_control::channel::button::joystick::manager* button;
    int joystickId;
    int buttonId;
};

// Small green/red LED indicator for the button header band.
class ButtonLED : public QWidget
{
    Q_OBJECT
public:
    explicit ButtonLED(QWidget* parent = nullptr)
        : QWidget(parent)
    {
        setFixedSize(16, 16);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    }
public slots:
    void setActive(bool active)
    {
        if (active_ != active) { active_ = active; update(); }
    }
protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(active_ ? QColor(0, 200, 0) : QColor(200, 0, 0));
        p.drawEllipse(rect().adjusted(1, 1, -1, -1));
    }
private:
    bool active_ = false;
};

namespace Ui {
    class Joystick_manager;
}

// Top‑level widget for joystick configuration.
//
// Builds dynamic controls for all axes, buttons and POVs of the currently
// selected device. Calibration values and role mappings are kept in sync
// with the QJoysticks backend and persisted automatically.  Unique role
// enforcement operates both within a single joystick and across all
// connected joysticks, eliminating assignment conflicts.
class Joystick_manager : public QWidget
{
    Q_OBJECT

public:
    explicit Joystick_manager(QWidget *parent = nullptr);
    ~Joystick_manager();

public slots:
    void update_roles_list();
    
    // Must be connected to the about2close signal (DirectConnection) so that
    // commitRolesToDevice() runs while remote_control::manager is still alive.
    // After this call all raw manager pointers held by axis/button/pov widgets
    // are nulled out so the destructor's commit call becomes a safe no-op.
    void prepareForShutdown();

signals:
    void calibration_mode_toggled(bool enabled);
    void reset_calibration(void);

protected:
    // remove a mapping role from every joystick except the currently active one
    void clearRoleFromOtherDevices(int role);

    void on_pushButton_reset_clicked();
    void on_pushButton_export_clicked();
    void on_pushButton_import_clicked();
    void on_pushButton_cal_axes_toggled(bool checked);

    bool eventFilter(QObject *obj, QEvent *ev) override;

private:
    int current_joystick_id = -1;

    Ui::Joystick_manager *ui;

    QJoysticks *joysticks = nullptr;
    QList<JoystickAxisBar *> axisBars_;
    QList<POVIndicator *> povIndicators_;
    void selectDevice(int index);
    QTreeWidgetItem *addInputGroup(const QString &name, int count);
    void addInput(QTreeWidgetItem *group, const QString &name, QWidget *indicator, QWidget *page);
    void add_axis(QTreeWidgetItem *group, int axis_id);
    void add_button(QTreeWidgetItem *group, int button_id);

    // write current manager settings (calibration ranges, output scaling, roles,
    // inversion) back to the QJoystickDevice struct so that it will be saved by
    // QJoysticks.  This centralises persistence logic and avoids scattered
    // device writes from the UI layer.
    void commitRolesToDevice();

    // One value widget per field of the currently displayed relay.
    struct FieldWidget {
        int role = 0;
        QLabel *valueLabel = nullptr;
    };
    QVector<FieldWidget> fieldWidgets;

    // pre-built hidden rows for EVERY non-UNUSED role; shown when assigned
    QHash<int, QWidget*> roleRows;
    QHash<int, QLabel*> roleValueLabels;

    // build (once) the full set of hidden role rows for every non-UNUSED enum
    void build_all_role_rows();

    // update a single role button's displayed value
    void update_role_value(int role, qreal mappedVal);

    // show/hide pre-built rows based on assignment list from background manager
    void on_role_assignments_changed(const QList<int>& assigned);

    void attachManagerToPov(POVIndicator *ind);
    // role values are obtained from sharedRoleValues (mapping lives in managers)
    
    struct OutputEntry {
        bool isCommand;
        int index; // Index in either relay or command list
        QString name;
        QString uid;
    };
    int selected_output_index = -1;
    QVector<OutputEntry> m_outputList;

    QString newOutputUid;
    void selectOutput(int index);
    void renameOutput();
    void toggleOutput(int index, bool enabled);

    template<class Channel>
    void bindRole(QComboBox *box, Channel *channel);
    void buildTargetSelectors(QFormLayout *form);
    void refreshTargetSelectors();

    void update_outputs_list();
    void buildRelayDetailPanel(QFormLayout *form, int relayIdx, remote_control::manager *gm);
    void buildCommandDetailPanel(QFormLayout *form, int cmdIdx, remote_control::manager *gm);
    void syncRelayPlotCheckboxes();
    void refresh_output_connectivity(int outputIdx);

    // guard against recursive UI rebuilds triggered by thread signals
    bool updating_relays = false;


private slots:
    void on_button_add_clicked();
    void on_button_remove_clicked();
    void update_joystick_list();

};

#endif // JOYSTICK_MANAGER_H
