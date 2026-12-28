#ifndef VEHICLE_REPORTS_VIEW_H
#define VEHICLE_REPORTS_VIEW_H

#include <QWidget>
#include <QTreeWidget>
#include <functional>
#include <QPointer>
#include <QTimer>
#include "mavlink_communication/vehicle_reports.h"

class CollapsibleGroup;
// Filters the shared history for one system and component. Refreshes are
// coalesced so bursts of vehicle events do not repeatedly rebuild the tree.
class VehicleReportsView : public QWidget
{
    Q_OBJECT
public:
    explicit VehicleReportsView(QWidget *parent = nullptr);
    void setStore(VehicleReportStore *store);
    void setTarget(int system, int component);
    void setLinkNameResolver(std::function<QString(quint64)> resolver)
    {
        linkName_ = std::move(resolver);
        changed();
    }

protected:
    void changeEvent(QEvent *event) override;

private:
    void refresh();
    void changed();
    QPointer<VehicleReportStore> store_;
    CollapsibleGroup *group_ = nullptr;
    QTreeWidget *history_ = nullptr;
    int system_ = -1, component_ = -1;
    std::function<QString(quint64)> linkName_;
    QTimer refreshTimer_;
};

#endif
