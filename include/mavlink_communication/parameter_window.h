#pragma once

#include "mavlink_communication/parameter_store.h"
#include <QWidget>

class connection_manager;
class mavlink_manager;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QProgressBar;
class QFormLayout;
class QCheckBox;
class QTabWidget;

// The view owns only the selected system's snapshot and uncommitted input.
class ParameterWindow : public QWidget
{
    Q_OBJECT
public:
    ParameterWindow(connection_manager *ports, mavlink_manager *manager, QWidget *parent = nullptr);

signals:
    void query(quint8 system);
    void fetch(quint8 system, ParameterRoute route);
    void read(quint8 system, ParameterRoute route, QString name);
    void edit(quint8 system, ParameterRoute route, QString name, QString previous, QString text,
              bool overrideRange = false);
    void clearAll();

private:
    void refreshPorts();
    void refreshSystems();
    void selectPort(quint64 id);
    void selectSystem();
    void showSnapshot(quint8 system, const ParameterSnapshot &data);
    void populateGroups();
    void populateNames();
    void showDetails();
    void submit(bool write);
    void updateActions();
    QString draftValue() const;
    bool hasDraft() const;
    void setDraft(const QString &text);
    quint8 systemId() const;
    ParameterRoute route() const;

    class Validator;
    Validator *validator_;
    connection_manager *ports_;
    mavlink_manager *manager_;
    ParameterSnapshot data_;
    QList<int> cached_;
    QComboBox *port_, *system_, *choices_;
    QProgressBar *progress_;
    QPushButton *fetch_, *read_, *write_, *reset_, *revert_;
    QCheckBox *override_, *modified_;
    QTabWidget *tabs_;
    QFormLayout *limits_, *details_;
    QListWidget *groups_, *names_;
    QLineEdit *search_, *editor_;
    QLabel *status_, *summary_, *description_, *hint_, *valueLabel_, *units_, *defaultValue_ = nullptr;
    QString currentName_, original_;
    quint8 selectedSystem_ = 0;
    quint64 selectedPort_ = 0;
    bool restoreRoute_ = true;
};
