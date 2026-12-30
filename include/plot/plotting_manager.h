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
#include <QWidget>
#include <QSplitter>
#include <QTreeWidget>
#include <QLineEdit>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QCheckBox>
#include <QToolButton>
#include <QTimer>

#include "plot/plot_canvas.h"

namespace Ui { class PlottingManager; }
class PlotSignalRegistry;
class SciDoubleSpinBox;
class PlotOverlay;
class QLabel;

class PlottingManager : public QWidget {
    Q_OBJECT
public:
    explicit PlottingManager(QWidget* parent = nullptr);
    ~PlottingManager();

private slots:
    void refreshSignalList();

    void onStyleChanged();

private:
    Ui::PlottingManager* ui;
    PlotSignalRegistry* registry_ = nullptr;

    void connectSignals();
    PlotOverlay *overlay_;
    int sidebarWidth_ = 360;
    void updateRefresh();
    void filterBrowser();
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void apply2DAxisSettings();
    void applyAxes();
    void buildSettingsTree();
    void updateSignalStyleRows();
    void updateGroupStyleRows();
    void updateGroups3DList();
    void setup3DGroupsTree();
    void refreshGroupBindings(const QVector<PlotSignalDef>& definitions);
    void onPlotModeChanged(int index);


    // Controls created programmatically and embedded into the tree
    QDoubleSpinBox* doubleTimeSpan = nullptr;
    QSpinBox*       spinMaxRate    = nullptr;
    QComboBox*      cmbTimeUnits   = nullptr;
    QCheckBox*      chkForceUpdate = nullptr;
    // X axis extras
    QSpinBox*       spinXTicks     = nullptr;
    QCheckBox*      chkShowXTicks  = nullptr;
    QCheckBox*      chkSciX        = nullptr;

    // X axis controls (for 3D plotting - replacing time-based controls)
    QComboBox*      cmbXType       = nullptr;
    QCheckBox*      checkXAutoExpand = nullptr;
    QCheckBox*      checkXAutoShrink = nullptr;
    SciDoubleSpinBox* doubleXMin     = nullptr;
    SciDoubleSpinBox* doubleXMax     = nullptr;

    // Y axis extras (shared between 2D/3D)
    QSpinBox*       spinYTicks     = nullptr;
    QCheckBox*      chkShowYTicks  = nullptr;
    QCheckBox*      chkSciY        = nullptr;

    // Separate Y-axis controls for 2D and 3D modes
    QComboBox*      cmbYType2D     = nullptr;
    QCheckBox*      checkYAutoExpand2D = nullptr;
    QCheckBox*      checkYAutoShrink2D = nullptr;
    SciDoubleSpinBox* doubleYMin2D   = nullptr;
    SciDoubleSpinBox* doubleYMax2D   = nullptr;

    QComboBox*      cmbYType3D     = nullptr;
    QCheckBox*      checkYAutoExpand3D = nullptr;
    QCheckBox*      checkYAutoShrink3D = nullptr;
    SciDoubleSpinBox* doubleYMin3D   = nullptr;
    SciDoubleSpinBox* doubleYMax3D   = nullptr;

    // Z axis controls (for 3D plotting)
    QComboBox*      cmbZType       = nullptr;
    QCheckBox*      checkZAutoExpand = nullptr;
    QCheckBox*      checkZAutoShrink = nullptr;
    SciDoubleSpinBox* doubleZMin     = nullptr;
    SciDoubleSpinBox* doubleZMax     = nullptr;
    // Z axis extras
    QSpinBox*       spinZTicks     = nullptr;
    QCheckBox*      chkShowZTicks  = nullptr;
    QCheckBox*      chkSciZ        = nullptr;

    QComboBox*      cmbLineStyle   = nullptr;
    QSpinBox*       spinLineWidth  = nullptr;
    QSpinBox*       spinDashLength = nullptr;
    QSpinBox*       spinGapLength = nullptr;
    QWidget*        dashLengthRow = nullptr;
    QWidget*        gapLengthRow  = nullptr;
    QToolButton*    btnPickColor   = nullptr;
    // Scatter plot settings
    QComboBox*      cmbScatterStyle = nullptr;
    QSpinBox*       spinScatterSize = nullptr;
    // Plot type selector
    QComboBox*      cmbPlotType    = nullptr;
    QLineEdit *axisLabels_[2][3] = {};
    QString timeTitle_;
    void editAxisTitle(Qt::Axis axis, QPoint position);

    // color indicators (small circular swatches)
    QWidget*        bgColorDot     = nullptr;
    QWidget*        lineColorDot   = nullptr;

    // Section items for show/hide based on signal selection
    QTreeWidgetItem* signalStyleSection = nullptr;
    QTreeWidgetItem* signalMathSection  = nullptr;

    // X-axis section items (separate widgets per mode)
    QTreeWidgetItem* xAxis2DItem = nullptr;
    QTreeWidgetItem* xAxis3DItem = nullptr;

    // Y-axis section items (separate widgets per mode)
    QTreeWidgetItem* yAxis2DItem = nullptr;
    QTreeWidgetItem* yAxis3DItem = nullptr;

    // 3D sections
    QTreeWidgetItem* camera3DSection = nullptr;
    QTreeWidgetItem* coordinateSection = nullptr;
    QTreeWidgetItem* zAxisSection = nullptr;
    void loadGroupSignals(const QVector<PlotSignalDef>& definitions);
    void editGroupSignals();
    QTreeWidgetItem *groupSignalsSection = nullptr;
    QComboBox *attitudeMode_ = nullptr;
    QVector<QComboBox *> signalFields_;
    QLabel *bindingError_ = nullptr;
    QComboBox *cameraTarget_ = nullptr;
    QTreeWidgetItem* groupStyleSection = nullptr;
    // Group Style controls (3D-only, visible when a single 3D group is selected)
    // Tail (time-history) controls
    QCheckBox*      chkTailEnable = nullptr;
    QDoubleSpinBox* editTailTimeSpan = nullptr; // seconds (spin box for tail time span)
    QWidget*        tailColorDot = nullptr;
    QToolButton*    btnTailPickColor = nullptr;
    QWidget*        tailPointColorRow = nullptr;
    QComboBox*      cmbTailPointStyle = nullptr;
    QSpinBox*       spinTailPointSize = nullptr;
    // Tail trajectory style (line/scatter similar to 2D signal style)
    QWidget*        tailLineColorDot = nullptr;
    QToolButton*    btnTailLinePickColor = nullptr;
    QWidget*        tailLineColorRow = nullptr;
    QComboBox*      cmbTailLineStyle = nullptr;
    QSpinBox*       spinTailLineWidth = nullptr;
    // Row widgets so label+control can be hidden as a unit
    QWidget*        tailTimeSpanRow = nullptr;
    QWidget*        tailPointStyleRow = nullptr;
    QWidget*        tailPointSizeRow = nullptr;
    QWidget*        tailLineStyleRow = nullptr;
    QWidget*        tailLineWidthRow = nullptr;
    // Dash controls (mirror 2D Signal Style)
    QWidget*        tailDashLengthRow = nullptr;
    QWidget*        tailGapLengthRow = nullptr;
    QSpinBox*       spinTailDashLength = nullptr;
    QSpinBox*       spinTailGapLength = nullptr;

    // Head (single point) controls
    // Row widgets so label+control can be hidden as a unit
    QWidget*        headColorRow = nullptr;
    QWidget*        headColorDot = nullptr;
    QToolButton*    btnHeadPickColor = nullptr;
    QComboBox*      cmbHeadPointStyle = nullptr;
    QSpinBox*       spinHeadPointSize = nullptr;
    QWidget*        headPointSizeRow = nullptr;

    // Ordering state
    QTreeWidget* signalTree_ = nullptr;
    bool loadingStyle_ = false;
    void updateEnabledSignals();
    QVector<QString> enabledOrdered_; // Enabled (shown) signals in display/legend order

    // 3D Groups data
    QVector<Plot3DGroup> groups3D_;
    QHash<QString, QString> bindingLabels_;

    int selectedGroupIndex_ = -1;

    // Each mode retains its own Y range across tab switches.
    struct AxisSettings {
        bool autoExpand = true;
        bool autoShrink = false;
        double minVal = -1.0;
        double maxVal = 1.0;
        bool logScale = false;
    };
    AxisSettings xSettings3D_, ySettings3D_, zSettings3D_, ySettings2D_;

    // Force update timer to animate plot with no data
    QTimer          forceTimer_;
};
