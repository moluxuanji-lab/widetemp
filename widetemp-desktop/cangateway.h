#pragma once
#include "canbus.h"
#include "fluentmotion.h"
#include "fluentui.h"
#include "localpreferences.h"
#include <QComboBox>
#include <QDialog>
#include <QFormLayout>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalBlocker>

inline QWidget *canGateway(CanBus *bus)
{
    auto *page=new QWidget;
    page->setMaximumWidth(FluentUI::NarrowPageMaxWidth);
    auto *layout=new QVBoxLayout(page);
    layout->setContentsMargins(24,12,24,24);
    layout->setSpacing(12);
    layout->addWidget(FluentUI::title(QObject::tr("CAN 网关"),"page",page));
    const auto key=QStringLiteral("can/usb");
    const auto saved=LocalPreferences::readValue(key).toMap();
    auto *card=FluentUI::card(QObject::tr("设备管理"),page);
    auto *form=new QFormLayout;
    form->setVerticalSpacing(12);
    form->setHorizontalSpacing(16);
    card->setSpacing(12);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    const auto choice=[](QFormLayout *rows,QString id,QString label) {
        auto *combo=new QComboBox;
        combo->setObjectName(id);
        combo->setAccessibleName(label);
        combo->setMaximumWidth(280);
        FluentUI::addFormRow(rows,label,combo);
        return combo;
    };
    auto *type=choice(form,"canDeviceType",QObject::tr("设备类型"));
    type->addItem("USBCAN-2E-U");
    auto *index=choice(form,"canDeviceIndex",QObject::tr("设备索引"));
    for (int i=0;i<8;++i) index->addItem(QString::number(i),i);
    index->setCurrentIndex(qBound(0,saved.value("index").toInt(),7));
    card->addLayout(form);
    auto *device=new QPushButton;
    device->setObjectName("canDeviceToggle");
    device->setProperty("primary",true);
    card->addWidget(device,0,Qt::AlignLeft);
    layout->addWidget(card->parentWidget());

    auto *channels=FluentUI::card(QObject::tr("CAN 通道"),page);
    auto *list=channels->parentWidget();
    list->setObjectName("canChannelList");
    layout->addWidget(list);
    auto *emptyHint=new QLabel(QObject::tr("打开设备后可配置 CAN0 / CAN1 波特率与工作模式。"), page);
    emptyHint->setObjectName(QStringLiteral("canGatewayEmptyHint"));
    emptyHint->setProperty("emptyHint", true);
    emptyHint->setWordWrap(true);
    layout->addWidget(emptyHint);
    new FluentUI::ResizeObserver(page, [page, layout] {
        const int edge = page->width() < 600 ? 16 : 24;
        layout->setContentsMargins(edge,12,edge,edge);
    });
    auto *problem=FluentUI::title({}, "body", page);
    problem->setObjectName(QStringLiteral("canGatewayError"));
    problem->setProperty("tone","danger");
    problem->setWordWrap(true);
    layout->addWidget(problem);
    layout->addStretch();

    const auto configure=[=](int mask) {
        if (!bus->deviceOpen() || bus->busy()) return;
        QDialog dialog(page);
        dialog.setObjectName("canChannelDialog");
        dialog.setWindowTitle(mask==3 ? QObject::tr("启动全部通道") : QObject::tr("启动 CAN%1").arg(mask-1));
        dialog.setMinimumWidth(350);
        auto *body=new QVBoxLayout(&dialog);
        body->setContentsMargins(20,20,20,20);
        body->setSpacing(16);
        auto *fields=new QFormLayout;
        body->addLayout(fields);
        auto *rate=choice(fields,"canRate",QObject::tr("波特率"));
        for (int n:CanBus::rates()) rate->addItem(QString::number(n)+" kbit/s",n);
        auto *mode=choice(fields,"canMode",QObject::tr("工作模式"));
        mode->addItems({QObject::tr("正常"),QObject::tr("只听")});
        const auto prefs=LocalPreferences::readValue(key).toMap();
        const auto options=prefs.value(mask==2 ? "can1" : "can0",prefs).toMap();
        const int speed=options.value("rate").toInt();
        rate->setCurrentIndex(rate->findData(CanBus::rates().contains(speed) ? speed : 250));
        mode->setCurrentIndex(options.value("listenOnly").toBool() ? 1 : 0);
        auto *buttons=new QHBoxLayout;
        auto *ok=new QPushButton(QObject::tr("确认"));
        ok->setObjectName("canConfirm");
        ok->setProperty("primary",true);
        auto *cancel=new QPushButton(QObject::tr("取消"));
        buttons->addStretch();
        buttons->addWidget(ok);
        buttons->addWidget(cancel);
        body->addLayout(buttons);
        QObject::connect(ok,&QPushButton::clicked,&dialog,&QDialog::accept);
        QObject::connect(cancel,&QPushButton::clicked,&dialog,&QDialog::reject);
        QObject::connect(bus,&CanBus::changed,&dialog,&QDialog::reject);
        FluentMotion::attachModalMotion(&dialog);
        if (dialog.exec()!=QDialog::Accepted) return;
        CanSettings cfg{mask==2 ? 1 : 0,rate->currentData().toInt(),mode->currentIndex()==1};
        if (mask==3) bus->startAll(cfg);
        else bus->openChannel(cfg);
    };

    std::array<QPushButton *,3> start{},stop{};
    std::array<QRadioButton *,2> route{};
    std::array<QLabel *,2> detail{};
    for (int i:{2,0,1}) {
        const int mask=i==2 ? 3 : 1<<i;
        const QString name=i==2 ? QObject::tr("全部通道") : QString("CAN%1").arg(i);
        auto *row=new QHBoxLayout;
        if (i==2) row->addWidget(new QLabel(name),1);
        else {
            route[i]=new QRadioButton(name);
            route[i]->setObjectName(QString("canRoute%1").arg(i));
            route[i]->setAccessibleName(QObject::tr("使用 %1 收发").arg(name));
            route[i]->setToolTip(QObject::tr("切换收发通道将停止当前监听和仿真发送"));
            QObject::connect(route[i],&QRadioButton::clicked,page,[=]{ bus->selectChannel(i); });
            row->addWidget(route[i],1);
        }
        start[i]=new QPushButton(QObject::tr("启动"));
        stop[i]=new QPushButton(QObject::tr("停止"));
        start[i]->setObjectName(QString("canStart%1").arg(i));
        stop[i]->setObjectName(QString("canStop%1").arg(i));
        start[i]->setAccessibleName(QObject::tr("启动%1").arg(name));
        stop[i]->setAccessibleName(QObject::tr("停止%1").arg(name));
        row->addWidget(start[i]);
        row->addWidget(stop[i]);
        channels->addLayout(row);
        if (i<2) {
            detail[i]=FluentUI::title({},"bodyQuiet",page);
            channels->addWidget(detail[i]);
        }
        QObject::connect(start[i],&QPushButton::clicked,page,[=]{ configure(mask); });
        QObject::connect(stop[i],&QPushButton::clicked,page,[=]{ bus->stopChannels(mask); });
    }
    const auto refresh=[=] {
        const bool idle=!bus->busy(), opened=bus->deviceOpen();
        type->setEnabled(idle && !opened);
        index->setEnabled(idle && !opened);
        device->setEnabled(idle);
        device->setText(opened ? QObject::tr("关闭设备") : QObject::tr("打开设备"));
        list->setVisible(opened);
        list->setEnabled(idle && opened);
        emptyHint->setVisible(!opened);
        const int mask=bus->runningMask();
        start[2]->setEnabled(!mask);
        stop[2]->setEnabled(mask!=0);
        auto prefs=LocalPreferences::readValue(key).toMap();
        const auto original=prefs;
        prefs["index"]=index->currentIndex();
        for (int i=0;i<2;++i) {
            const bool running=mask & (1<<i);
            start[i]->setEnabled(!running);
            stop[i]->setEnabled(running);
            route[i]->setEnabled(running);
            route[i]->setAutoExclusive(false);
            route[i]->setChecked(bus->ready() && bus->selected()==i);
            route[i]->setAutoExclusive(true);
            detail[i]->setVisible(running);
            if (!running) continue;
            const auto cfg=bus->settings(i);
            detail[i]->setText(QObject::tr("%1 kbit/s · %2").arg(cfg.kbps)
                .arg(cfg.listenOnly ? QObject::tr("只听") : QObject::tr("正常")));
            prefs[QString("can%1").arg(i)]=QVariantMap{{"rate",cfg.kbps},{"listenOnly",cfg.listenOnly}};
        }
        QString error=bus->lastError();
        if (idle && opened && error.isEmpty() && prefs!=original && !LocalPreferences::saveValues({{key,prefs}}))
            error=QObject::tr("本机参数未保存。");
        problem->setText(error);
        problem->setVisible(!error.isEmpty());
    };
    QObject::connect(bus,&CanBus::changed,page,refresh);
    QObject::connect(device,&QPushButton::clicked,page,[=] {
        if (bus->deviceOpen()) bus->close();
        else bus->openDevice(index->currentIndex());
    });
    refresh();
    return page;
}
