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
class QTabWidget;

class FlashMapBarWidget;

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

private:
    struct SlotUi {
        FirmwareImage::Slot slot = FirmwareImage::Slot::Bootloader;
        QWidget *card = nullptr;
        QCheckBox *enableCheck = nullptr;
        QWidget *dropZone = nullptr;
        QPushButton *pickBtn = nullptr;
        QPushButton *clearBtn = nullptr;
        QLabel *errorLabel = nullptr;
        QLabel *fileVal = nullptr;
        QLabel *sizeVal = nullptr;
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
    QLineEdit *m_dllPathEdit = nullptr;
    QPushButton *m_dllConfigBtn = nullptr;
    QComboBox *m_probeCombo = nullptr;
    QPushButton *m_refreshProbesBtn = nullptr;
    QComboBox *m_speedCombo = nullptr;
    QPushButton *m_connectBtn = nullptr;
    QPushButton *m_disconnectBtn = nullptr;
    QPushButton *m_resetBtn = nullptr;
    QPushButton *m_goBtn = nullptr;
    QPushButton *m_haltBtn = nullptr;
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
    QPushButton *m_verifyBtn = nullptr;
    QPushButton *m_blankBtn = nullptr;
    QPushButton *m_eraseBtn = nullptr;
    QPushButton *m_readbackBtn = nullptr;
    QPushButton *m_cancelBtn = nullptr;
    std::array<QLabel *, 5> m_steps{};
    std::array<QString, 5> m_stepStates{};
    QProgressBar *m_progressBar = nullptr;
    QLabel *m_progressPhase = nullptr;
    QLabel *m_progressStats = nullptr;
    QWidget *m_resultBanner = nullptr;
    QLabel *m_resultLabel = nullptr;
    QPushButton *m_resultAction1 = nullptr;
    QPushButton *m_resultAction2 = nullptr;

    // Card 4: Log & Hex View
    QTabWidget *m_consoleTabs = nullptr;
    QComboBox *m_logFilter = nullptr;
    QPushButton *m_copyLogBtn = nullptr;
    QPushButton *m_exportLogBtn = nullptr;
    QPushButton *m_clearLogBtn = nullptr;
    QPlainTextEdit *m_logView = nullptr;
    QVector<LogEntry> m_logs;

    QComboBox *m_hexSourceCombo = nullptr;
    QLineEdit *m_hexAddrEdit = nullptr;
    QPushButton *m_hexJumpBtn = nullptr;
    QPushButton *m_hexVecBtn = nullptr;
    QPushButton *m_hexTailBtn = nullptr;
    QPushButton *m_hexDiffBtn = nullptr;
    QPushButton *m_hexSaveBtn = nullptr;
    QPlainTextEdit *m_hexView = nullptr;
    QLabel *m_hexInfo = nullptr;
    QPushButton *m_hexPrevBtn = nullptr;
    QPushButton *m_hexNextBtn = nullptr;

    // Readback & Verify mismatch state
    QString m_readbackMode;
    QString m_readbackLabel;
    quint32 m_readbackBase = 0;
    QByteArray m_readbackData;
    QString m_readbackCrc;
    JLinkVerifyResult m_lastVerify;
    int m_hexOffset = 0;
    QString m_resultTone;
    QString m_connNoticeTone;
    QString m_connPillState;
    bool m_cancelPending = false;

    SlotUi &slotUi(FirmwareImage::Slot slot);
    const SlotUi &slotUi(FirmwareImage::Slot slot) const;
    QVector<JLinkFlashTask> selectedValidTasks() const;
    bool hasInvalidEnabledSlot() const;
    int selectedSpeedKhz() const;

    void buildUi();
    void buildConnectionCard(QWidget *parent);
    void buildFirmwareCard(QWidget *parent);
    void buildActionsCard(QWidget *parent);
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
    void renderHex();
    void showConnNotice(const QString &tone, const QString &text);
    void showResult(const QString &tone, const QString &text,
                    const QString &action1 = {}, std::function<void()> cb1 = {},
                    const QString &action2 = {}, std::function<void()> cb2 = {});
    void resetStepper();
    void jumpToVerifyMismatch();
    void saveReadbackBin();
    void openDllConfigDialog();
    void openEraseDialog();
    void openReadbackDialog();
    void pickFirmwareFile(FirmwareImage::Slot slot);
    void clearSlot(FirmwareImage::Slot slot);
    void startFlashAction();

    std::function<void()> m_resultCb1;
    std::function<void()> m_resultCb2;
};
