// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "firmwareimage.h"
#include "jlinkdriver.h"

#include <QWidget>
#include <array>
#include <memory>

class QCheckBox;
class QComboBox;
class QFrame;
class QGridLayout;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;

class FlashMapBarWidget;
class FlashStepperWidget;
class FlashProgressBarWidget;

class JLinkFlasherWidget final : public QWidget {
    Q_OBJECT
public:
    explicit JLinkFlasherWidget(QWidget *parent = nullptr,
                                std::unique_ptr<JLinkDriver> driver = {});
    ~JLinkFlasherWidget() override;

    void setUseNativeFileDialogs(bool enabled) { m_useNativeDialogs = enabled; }
    void refreshEnvironment();
    bool loadFirmwareFile(FirmwareImage::Slot slot, const QString &filePath);
    static bool saveBytesAtomically(const QString &path, const QByteArray &data, QString *error);

protected:
    bool event(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;

private:
    struct SlotUi {
        FirmwareImage::Slot slot = FirmwareImage::Slot::Bootloader;
        QWidget *card = nullptr;
        QCheckBox *enableCheck = nullptr;
        QWidget *dropZone = nullptr;
        QLabel *fileLabel = nullptr;
        QPushButton *pickBtn = nullptr;
        QPushButton *clearBtn = nullptr;
        QLabel *errorLabel = nullptr;
        QLabel *rangeVal = nullptr;
        QLabel *vectorVal = nullptr;
        QLabel *crcVal = nullptr;
        QLabel *shaVal = nullptr;

        bool enabled = true;
        FirmwareImage::ParsedImage image;
        QString status; // empty, ready, flashing, verified, error
    };

    struct LogEntry {
        QString timestamp;
        QString level;
        QString message;
    };

    std::unique_ptr<JLinkFlasherService> m_service;
    bool m_useNativeDialogs = true;
    bool m_narrowLayout = false;
    bool m_envInitialized = false;

    QString m_customDllPath;
    JLinkTargetInfo m_target;
    QVector<JLinkProbeInfo> m_probes;
    quint32 m_selectedSn = 0;

    // Card 1: Connection
    QGridLayout *m_connGrid = nullptr;
    QWidget *m_connLeft = nullptr;
    QWidget *m_connRight = nullptr;
    QLabel *m_connPill = nullptr;
    QLabel *m_connNotice = nullptr;
    QComboBox *m_dllCombo = nullptr;
    QPushButton *m_dllConfigBtn = nullptr;
    QComboBox *m_probeCombo = nullptr;
    QPushButton *m_refreshProbesBtn = nullptr;
    QComboBox *m_speedCombo = nullptr;
    QPushButton *m_connectBtn = nullptr;
    QPushButton *m_disconnectBtn = nullptr;
    QPushButton *m_goBtn = nullptr;
    QList<QFrame *> m_infoDividers;
    QLabel *m_infoDllVer = nullptr;
    QLabel *m_infoVtref = nullptr;
    QLabel *m_infoMcu = nullptr;
    QLabel *m_infoDpid = nullptr;
    QLabel *m_infoFw = nullptr;
    QLabel *m_infoTargetState = nullptr;

    // Card 2: Flash Map + Slots
    FlashMapBarWidget *m_flashMap = nullptr;
    QFrame *m_legendBlSwatch = nullptr;
    QFrame *m_legendAppSwatch = nullptr;
    QFrame *m_legendTailSwatch = nullptr;
    QGridLayout *m_slotsGrid = nullptr;
    std::array<SlotUi, 2> m_slots;

    // Card 3: Actions & Progress
    QCheckBox *m_optErase = nullptr;
    QCheckBox *m_optVerify = nullptr;
    QCheckBox *m_optReset = nullptr;
    QCheckBox *m_optChipErase = nullptr;
    QLabel *m_chipEraseWarn = nullptr;
    QPushButton *m_flashBtn = nullptr;
    QFrame *m_actionDivider = nullptr;
    QFrame *m_progressPanel = nullptr;
    FlashStepperWidget *m_stepper = nullptr;
    FlashProgressBarWidget *m_progressBar = nullptr;
    QLabel *m_progressPhase = nullptr;
    QLabel *m_progressStats = nullptr;
    QString m_progressTone;
    QString m_progressPhaseText;
    QWidget *m_resultBanner = nullptr;
    QLabel *m_resultLabel = nullptr;
    QPushButton *m_resultAction1 = nullptr;
    QPushButton *m_resultAction2 = nullptr;

    // Card 3: Log
    QComboBox *m_logFilter = nullptr;
    QPushButton *m_copyLogBtn = nullptr;
    QPushButton *m_exportLogBtn = nullptr;
    QPushButton *m_clearLogBtn = nullptr;
    QPlainTextEdit *m_logView = nullptr;
    QVector<LogEntry> m_logs;

    // Verify mismatch state
    JLinkVerifyResult m_lastVerify;
    QString m_resultTone;
    QString m_connNoticeTone;
    QString m_connPillState;
    bool m_cancelPending = false;
    bool m_lastOpBusy = false;

    SlotUi &slotUi(FirmwareImage::Slot slot);
    const SlotUi &slotUi(FirmwareImage::Slot slot) const;
    QVector<JLinkFlashTask> selectedValidTasks() const;
    bool hasInvalidEnabledSlot() const;
    int selectedSpeedKhz() const;

    void buildUi();
    void buildConnectionCard(QWidget *parent);
    void buildFirmwareCard(QWidget *parent);
    void buildConsoleCard(QWidget *parent);
    void wireService();

    void applyResponsiveLayout(bool force = false);
    void applyThemeColors();
    void refreshConnectionUi();
    void refreshSlotUi(FirmwareImage::Slot slot);
    void refreshFlashMap();
    void refreshActionButtons();
    void refreshStepper();
    void appendLog(const QString &level, const QString &message);
    void renderLogs();
    void showConnNotice(const QString &tone, const QString &text);
    void showResult(const QString &tone, const QString &text,
                    const QString &action1 = {}, std::function<void()> cb1 = {},
                    const QString &action2 = {}, std::function<void()> cb2 = {});
    void resetStepper();
    void updateProgressPhase(const QString &text, const QString &tone);
    void pickCustomDllFile();
    void pickFirmwareFile(FirmwareImage::Slot slot);
    void clearSlot(FirmwareImage::Slot slot);
    void startFlashAction();

    std::function<void()> m_resultCb1;
    std::function<void()> m_resultCb2;
};
