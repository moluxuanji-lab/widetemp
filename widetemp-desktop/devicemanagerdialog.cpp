#include "devicemanagerdialog.h"
#include "ui_devicemanagerdialog.h"
#include "configmanager.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QFile>

DeviceManagerDialog::DeviceManagerDialog(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::DeviceManagerDialog)
{
    ui->setupUi(this);
    loadDevices();
}

DeviceManagerDialog::~DeviceManagerDialog()
{
    delete ui;
}

void DeviceManagerDialog::loadDevices()
{
    auto devs = ConfigManager::instance()->devices();
    ui->tableDevices->setRowCount(devs.size());
    ui->tableDevices->setColumnCount(3);
    ui->tableDevices->setHorizontalHeaderLabels({"名称", "地址", "端口"});
    for (int i = 0; i < devs.size(); ++i) {
        ui->tableDevices->setItem(i, 0, new QTableWidgetItem(devs[i].name));
        ui->tableDevices->setItem(i, 1, new QTableWidgetItem(devs[i].address));
        ui->tableDevices->setItem(i, 2, new QTableWidgetItem(QString::number(devs[i].port)));
    }
}

void DeviceManagerDialog::on_btnAdd_clicked()
{
    ui->tableDevices->insertRow(ui->tableDevices->rowCount());
}

void DeviceManagerDialog::on_btnRemove_clicked()
{
    int row = ui->tableDevices->currentRow();
    if (row >= 0)
        ui->tableDevices->removeRow(row);
}

void DeviceManagerDialog::on_btnSave_clicked()
{
    QJsonArray devArr;
    for (int i = 0; i < ui->tableDevices->rowCount(); ++i) {
        QJsonObject o;
        o["name"] = ui->tableDevices->item(i, 0)->text();
        o["address"] = ui->tableDevices->item(i, 1)->text();
        o["port"] = ui->tableDevices->item(i, 2)->text().toInt();
        devArr.append(o);
    }
    QJsonObject root, net;
    net["devices"] = devArr;
    net["defaultPort"] = 7000;
    net["byteOrder"] = "little";
    root["network"] = net;
    QFile f("config.json");
    if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        f.write(QJsonDocument(root).toJson());
        f.close();
    }
}

void DeviceManagerDialog::setDeviceOnlineState(const QString& name, bool online)
{
    for (int i = 0; i < ui->tableDevices->rowCount(); ++i) {
        if (ui->tableDevices->item(i, 0) &&
            ui->tableDevices->item(i, 0)->text() == name) {

            if (online) {
                ui->tableDevices->item(i, 0)->setBackground(Qt::green);
            } else {
                ui->tableDevices->item(i, 0)->setBackground(Qt::gray);
            }
        }
    }
}
