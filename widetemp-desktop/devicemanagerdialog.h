#ifndef DEVICEMANAGERDIALOG_H
#define DEVICEMANAGERDIALOG_H

#include <QWidget>

namespace Ui {
class DeviceManagerDialog;
}

class DeviceManagerDialog : public QWidget {
    Q_OBJECT
public:
    explicit DeviceManagerDialog(QWidget *parent = nullptr);
    ~DeviceManagerDialog();

private slots:
    void on_btnAdd_clicked();
    void on_btnRemove_clicked();
    void on_btnSave_clicked();
public slots:
    void setDeviceOnlineState(const QString& name, bool online);

private:
    Ui::DeviceManagerDialog *ui;
    void loadDevices();
};

#endif // DEVICEMANAGERDIALOG_H
