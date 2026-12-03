#include "cansenderwidget.h"
#include "ui_cansenderwidget.h"
#include "cansender.h"
#include <QDateTime>
#include <QDebug>

cansenderwidget::cansenderwidget(QWidget *parent) :
    QWidget(parent),
    ui(new Ui::cansenderwidget)
{
    ui->setupUi(this);

    //温度设置控件初始化
    ui->spinTemp->setRange(0, 200);
    ui->spinTemp->setValue(60);
    //柜号下拉菜单初始化
    ui->comboCabinet->clear();
    for (int i = 1; i <= 4; ++i) {
        ui->comboCabinet->addItem(QString("%1号电磁柜").arg(i), i);
    }
    ui->comboCabinet->setCurrentIndex(0);

    //定时刷新预览时间标签
    QTimer* timerPreview = new QTimer(this);
    connect(timerPreview, &QTimer::timeout, this, [this] {
        QDateTime now = QDateTime::currentDateTime();
        ui->lblTimePreview->setText(now.toString("yyyy-MM-dd HH:mm:ss"));
    });
    timerPreview->start(1000);
    ui->lblSendStatus->setStyleSheet(
        "QLabel { "
        "font-size: 18px; font-weight: bold; color: white; "
        "background-color: #2c3e50; border: 2px solid #34495e; border-radius: 6px;"
        "padding: 6px; }");

    QTimer::singleShot(0, this, [this](){
        on_btnStartSend_clicked();
    });//程序启动后自动开始持续发送
}

cansenderwidget::~cansenderwidget()
{
    delete ui;
}

void cansenderwidget::on_btnStartSend_clicked()
{
    if (!m_sender) {
        ui->lblSendStatus->setText("Sender未初始化");
        ui->lblSendStatus->setStyleSheet("color:red;font-size:14px;font-weight:bold;");
        return;
    }

    if (!m_sendTimer) {
        m_sendTimer = new QTimer(this);
        connect(m_sendTimer, &QTimer::timeout, this, [this]() {
            if (m_sendTempFirst) {
                //发送温度报文
                quint8 tempRaw = static_cast<quint8>(ui->spinTemp->value());
                quint8 cabinetNo = static_cast<quint8>(ui->comboCabinet->currentData().toInt());
                m_sender->sendTemperature(tempRaw, cabinetNo);
                ui->lblSendStatus1->setText(
                    QString("发送温度: 原始值=%1, 柜号=%2").arg(tempRaw).arg(cabinetNo));
                ui->lblSendStatus1->setStyleSheet("color:white;font-size:14px;font-weight:bold;");
            } else {
                //发送时间报文
                QDateTime now = QDateTime::currentDateTime();
                m_sender->sendTime(
                    now.date().year(),
                    now.date().month(),
                    now.date().day(),
                    now.time().hour(),
                    now.time().minute(),
                    now.time().second()
                    );
                ui->lblSendStatus1->setText(
                    QString("发送时间: %1").arg(now.toString("yyyy-MM-dd HH:mm:ss")));
                ui->lblSendStatus1->setStyleSheet("color:white;font-size:14px;font-weight:bold;");
            }
            m_sendTempFirst = !m_sendTempFirst;
        });
    }

    m_sendTimer->start(1000); //每秒调用一次 timeout（交替发送）
    ui->lblSendStatus->setText("▶ 持续发送已启动");
    ui->lblSendStatus->setStyleSheet("color:white;font-size:14px;font-weight:bold;");

    if (!m_animTimer) {
        m_animTimer = new QTimer(this);
        connect(m_animTimer, &QTimer::timeout, this, [this]() {
            static const QStringList frames = {
                ":/init/image/icon/sending1.png",
                ":/init/image/icon/sending2.png",
                ":/init/image/icon/sending3.png"
            };
            ui->lblSendStatus->setText(
                QString("<img src='%1' style='max-width:30px;max-height:30px;'> "
                        "<span style='color:white;font-weight:bold;font-size:20px;'>正在发送...</span>")
                    .arg(frames[m_animFrame]));
            m_animFrame = (m_animFrame + 1) % frames.size();
        });
    }
    m_animFrame = 0;
    m_animTimer->start(400);   //每0.4s切换一帧图标
}

void cansenderwidget::on_btnstopsend_clicked()
{
    if (m_sendTimer && m_sendTimer->isActive()) m_sendTimer->stop();
    if (m_animTimer && m_animTimer->isActive()) m_animTimer->stop();

    ui->lblSendStatus->setText(
        QString("<img src=':/init/image/icon/stopsend.png' "
                "style='max-width:30px;max-height:30px;'> "
                "<span style='color:orange;font-weight:bold;font-size:20px;'>持续发送已停止</span>"));
}
