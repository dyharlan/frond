#include "HostBattery.h"
#include <QFutureWatcher>
#include <QtConcurrent>
#include "DimText.h"
#include "MainWindow.h"
#include "InstallerRunner.h"
#include "DanaViewControls.h"
#include "LicencesDialog.h"
#include "FirmwareInput.h"
#include "CardFilesWindow.h"
#include "Dialogs.h"
#include "FirmwareStore.h"
#include "AudioQualification.h"
#include "ConnectionsWindow.h"
#include "LinkCommon.h"
#include "CardsWindow.h"
#include "SyncWindow.h"
#include "ZaurusPcLinkDialog.h"
#include "RunningRules.h"
#include "RunningPanels.h"
#include <QCursor>
#include <QCoreApplication>
#include <QFileSystemWatcher>
#include <QJsonObject>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QAction>
#include "ControlsEditor.h"
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QSaveFile>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QApplication>
#include <QShortcut>
#include <QGuiApplication>
#include <QScreen>
#include <QWindow>
#include <QScrollArea>
#include <QSpinBox>
#include <QSlider>
#include <QSignalBlocker>
#include <QScopeGuard>
#include "WindowScale.h"
#include "Webcams.h"
#include <QStandardItemModel>
#include <QHBoxLayout>
#include <QLabel>
#include <QListView>
#include <QLineEdit>
#include <QInputDialog>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTimer>
#include <QSaveFile>
#include <QtPrintSupport/QPrintDialog>
#include <QtPrintSupport/QPrinter>
#include <QVBoxLayout>
#include "LinkedCards.h"
#include <functional>

// The Camera list, read again each time it opens so a webcam plugged in later shows up.
class CameraBox : public QComboBox {
public:
    using QComboBox::QComboBox;
    std::function<void()> beforePopup;
    void showPopup() override {
        if (beforePopup) beforePopup();
        QComboBox::showPopup();
    }
};

// frond-68k sits beside the ARM core: out/frond-68k in a build tree, frond-68k-core when installed.
static QString siblingCore68k(const QString& core) {
    if (core.isEmpty()) return {};
    const QFileInfo info(core);
    const auto name = info.fileName();
    // A .exe suffix stays at the end: frond.exe gives frond-68k.exe.
    const auto suffix = name.endsWith(QLatin1String(".exe")) ? QStringLiteral(".exe") : QString();
    const auto base = name.left(name.size() - suffix.size());
    const auto sibling = base == QLatin1String("frond-core") ? QStringLiteral("frond-68k-core") : base + QStringLiteral("-68k") + suffix;
    return info.absolutePath() + '/' + sibling;
}

MainWindow::MainWindow(const QString& core, const QString& core68k)
    : core(core), core68k(core68k.isEmpty() ? siblingCore68k(core) : core68k) {
    frondCards::defaultCore() = core;
    setMidiPortsCore(core);
    setControllerCore(core);
    setWindowTitle(tr("Frond"));
    resize(620, 650);
    restoreGeometry(settings.value("windowGeometry").toByteArray());
    auto* outer = new QWidget(this);
    auto* outerLayout = new QVBoxLayout(outer);
    home = new QWidget(outer);
    home->setObjectName("home");
    auto* homeLayout = new QVBoxLayout(home);
    homeLayout->setContentsMargins(0, 0, 0, 0);
    auto* title = new QLabel(tr("Devices"), home);
    auto titleFont = title->font();
    titleFont.setPointSizeF(titleFont.pointSizeF() * 1.4); titleFont.setBold(true);
    title->setFont(titleFont);
    homeLayout->addWidget(title);
    sessionList = new QListWidget(home);
    sessionList->setObjectName("sessionList");
    sessionList->setContextMenuPolicy(Qt::CustomContextMenu);
    sessionList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    sessionList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    sessionList->setMinimumHeight(260);
    homeLayout->addWidget(sessionList, 1);
    emptyNote = new QLabel(tr("No devices yet. Click Add device to set one up."), home);
    emptyNote->setObjectName("emptyNote");
    emptyNote->setWordWrap(true);
    homeLayout->addWidget(emptyNote);
    auto* homeButtons = new QHBoxLayout;
    addButton = new QPushButton(tr("Add device"), home);
    addButton->setObjectName("addDevice");
    startButton = new QPushButton(tr("Start"), home);
    startButton->setObjectName("start"); startButton->setDefault(true);
    homeButtons->addWidget(addButton); homeButtons->addStretch(); homeButtons->addWidget(startButton);
    homeLayout->addLayout(homeButtons);
    outerLayout->addWidget(home, 1);
    connect(addButton, &QPushButton::clicked, this, &MainWindow::addDevice);
    connect(startButton, &QPushButton::clicked, this, &MainWindow::start);
    connect(sessionList, &QListWidget::itemActivated, this, [this] { start(); });
    connect(sessionList, &QListWidget::currentItemChanged, this, [this] { refresh(); });
    connect(sessionList, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
        if (auto* item = sessionList->itemAt(at)) {
            sessionList->setCurrentItem(item);
            std::unique_ptr<QMenu> menu(rowMenu(item->data(Qt::UserRole).toString(), this));
            menu->exec(sessionList->viewport()->mapToGlobal(at));
        }
    });
    // The running controls sit in four panels under the bar. The ones the bar or the Machine menu
    // already offers are made here, hidden, so each has one handler.
    // Running: a strip for the hidden bar over the Palm and its panel side by side.
    runArea = new QWidget(outer);
    runArea->setObjectName("runArea");
    auto* runLayout = new QVBoxLayout(runArea);
    runLayout->setContentsMargins(0, 0, 0, 0); runLayout->setSpacing(0);
    barHandle = new BarHandle(runArea);
    runLayout->addWidget(barHandle);
    auto* body = bodyLayout = new QHBoxLayout;
    body->setSpacing(0);
    palmHolder = new PalmHolder(runArea);
    palmHolder->hide();
    panels = new PanelHost(runArea);
    body->addWidget(palmHolder, 1);
    body->addWidget(panels);
    runLayout->addLayout(body, 1);
    outerLayout->addWidget(runArea, 1);
    runArea->hide();
    barHandle->hide();
    connect(barHandle, &BarHandle::clicked, this, [this] { setBarShown(true); });
    runArea->installEventFilter(this);
    overlayTimer = new QTimer(this);
    overlayTimer->setSingleShot(true);
    overlayTimer->setInterval(runningRules::fullScreenHideMs);
    connect(overlayTimer, &QTimer::timeout, this, [this] {
        if (!fullScreenOn) return;
        if (runningRules::barStaysInFullScreen(runningBar->underMouse(), QApplication::activePopupWidget() != nullptr, panels->current() >= 0))
            overlayTimer->start();
        else showOverlayBar(false);
    });
    // The pointer over the Palm only reaches the core, so the top edge is watched here.
    edgeTimer = new QTimer(this);
    edgeTimer->setInterval(15);
    connect(edgeTimer, &QTimer::timeout, this, [this] {
        if (!fullScreenOn || overlayBarShown) { edgeTimer->stop(); return; }
        if (runningRules::revealBar(QCursor::pos(), QRect(runArea->mapToGlobal(QPoint(0, 0)), runArea->size()))) {
            showOverlayBar(true);
            overlayTimer->start();
        }
    });
    drivers = new QWidget(this);
    drivers->hide();
    auto* root = drivers;
    auto* appsLayout = panels->addPage(tr("Applications"));
    auto* cardLayout = panels->addPage(tr("Storage"));
    auto* displayLayout = panels->addPage(tr("Display"));
    auto* connectionsLayout = panels->addPage(tr("Connections"));
    settingsDialog = new SettingsDialog(this);
    settingsDialog->resume->setChecked(settings.value("resume", true).toBool());
    connect(settingsDialog->resume, &QCheckBox::toggled, this, [this](bool enabled) { settings.setValue("resume", enabled); });
    auto button = [&](const QString& text, const char* name, bool plain = false) {
        auto* b = new QPushButton(text, root);
        b->setObjectName(name);
        if (!plain) runningButtons << b;
        return b;
    };
    appsPanel = new AppsPanel(root);
    appsLayout->addWidget(appsPanel, 1);
    connect(appsPanel, &AppsPanel::installRequested, this, [this] {
        if (frondFirmware::isZaurus(currentDevice())) {
            installFiles(QFileDialog::getOpenFileNames(this, tr("Queue IPK packages"), {}, tr("Qtopia packages (*.ipk)")));
            return;
        }
        if (frondFirmware::isPsion(currentDevice())) {
            installFiles(QFileDialog::getOpenFileNames(this, tr("Install application"), {}, tr("EPOC installers (*.sis);;All files (*)")));
            return;
        }
        const auto paths = frondFirmware::installsToCard(currentDevice())
            ? QFileDialog::getOpenFileNames(this, tr("Copy to the SD card"), {}, tr("Windows CE programs (*.cab);;All files (*)"))
            : QFileDialog::getOpenFileNames(this, tr("Install application"), {}, tr("Palm databases (*.prc *.pdb);;All files (*)"));
        installFiles(paths);
    });
    connect(appsPanel, &AppsPanel::refreshInstalledPrograms, this, [this] {
        if (send("winmo-apps")) appsPanel->loadingInstalledPrograms();
    });
    connect(&client, &DesktopClient::installedPrograms, appsPanel, &AppsPanel::showInstalledPrograms);
    connect(appsPanel, &AppsPanel::otherRequested, this, &MainWindow::otherDatabase);
    connect(appsPanel, &AppsPanel::launchRequested, this, [this](const QString& name) { send("launch-app", name); });
    connect(appsPanel, &AppsPanel::exportAllRequested, this, [this] {
        const auto path = outputFile(tr("Export RAM databases"), tr("ZIP archives (*.zip)"), "Palm databases.zip");
        if (!path.isEmpty()) send("export", path);
    });
    connect(appsPanel, &AppsPanel::exportRequested, this, [this](const QString& name) { exportDatabase(name); });
    connect(appsPanel, &AppsPanel::deleteRequested, this, &MainWindow::deleteApplication);

    // The buttons shown depend on the card's state; refresh() picks them.
    storageHeading = new QLabel(tr("SD card"), root);
    storageHeading->setObjectName("storageHeading");
    cardLayout->addWidget(storageHeading);
    printerPanel = new PrinterPanel(root);
    connectionsLayout->addWidget(printerPanel);
    connect(printerPanel, &PrinterPanel::portChosen, this, [this](const QString& port) {
        const bool printer = port == "printer";
        usbPrint.stage = printer ? PrinterStage::Attach : PrinterStage::None;
        if (!(printer ? send("printer", "attach on") : send("usb-port", port))) {
            usbPrint.stage = PrinterStage::None;
            printerPanel->setPort(runningPreferences.usbPort);
            notify(tr("Wait a moment and try again."));
            return;
        }
        runningPreferences.usbPort = port;
        printerPanel->setLinkReadout(port == "wifi" ? frondPrint::wifiReadout({true, false, false, "wifi", {}}) : QString());
        savePeripherals();
    });
    connect(printerPanel, &PrinterPanel::moduleChosen, this, [this](bool on) {
        if (!send("network-mode", on ? "wireless" : "disabled")) {
            printerPanel->setModuleOn(runningPreferences.wifiModule);
            notify(tr("Wait a moment and try again."));
            return;
        }
        runningPreferences.wifiModule = on;
        printerPanel->setModuleReadout(frondPrint::moduleReadout("off", on));
        savePeripherals();
    });
    usbPrint = PrintSource{"printer", printerPanel};
    // The infrared printer has only the received-job choices; its mode is the Infrared beaming picker.
    irPrint = PrintSource{"irprinter", new PrinterPanel(root, true)};
    connectionsLayout->addWidget(irPrint.panel);
    for (auto* source : {&usbPrint, &irPrint}) {
        auto* panel = source->panel;
        connect(panel, &PrinterPanel::pdfRequested, this, [this, source] { printerSavePdf(*source); });
        connect(panel, &PrinterPanel::printRequested, this, [this, source] { printerPrint(*source); });
        connect(panel, &PrinterPanel::rawRequested, this, [this, source] { printerSaveRaw(*source); });
        connect(panel, &PrinterPanel::discardRequested, this, [this, source] {
            printerClearHeld(*source);
            if (source == &usbPrint ? !printerPanel->plugged() : runningPreferences.infrared != "printer") return;
            source->stage = PrinterStage::Discard;
            if (!send(source->command, "clear")) source->stage = PrinterStage::None;
        });
    }
    // A switch between apps waiting for the background slot goes once it's free.
    connect(&client, &DesktopClient::backgroundResult, this, [this] { QTimer::singleShot(0, this, [this] { sendAppActive(); sendVoiceKey(); sendPartnershipAnswer(); }); });
    connect(&client, &DesktopClient::backgroundResult, this, [this](const QString& command, bool ok, const QString& message) {
        if (command == "speed-state" && runningPreferences.showMips) {
            palmHolder->setMips(ok ? message : QString());
            const auto figure = ok ? runningRules::speedFigure(message) : QString();
            if (figure != speedText) { speedText = figure; if (!embedded) updateBarMachine(); }
        }
        if (command == "voice-key") {
            if (ok) voiceSent = message == "down"; else voiceWanted = voiceSent = false;
        }
        if (command == "gamepad-state" && ok) gamepadReply(message);
        if (command == "activesync-answer" && !ok) log->appendPlainText(command + ": " + message);
        if (command == "cradle-setting") showCradle(ok ? message : QString());
        if (command == "zaurus-hardware" && ok) showZaurusHardware(message);
        if (command == "zaurus-remote-state" && zaurusRemoteState.isEmpty()) {
            zaurusRemoteState = ok ? message : QStringLiteral("unavailable");
            refresh();
        }
        if (command == "battery-state" || command == "battery") {
            if (command == "battery" && !ok) { batterySent.clear(); failure(message); return; }
            if (!ok) return;
            batteryKnown = true;
            batterySupported = message != "unavailable";
            batteryChargingSupported = !message.endsWith(" no-charging");
            batteryTimer->start(60000);
            showBattery();
            if (runningPreferences.batteryMode == "host") readHostBattery();
            else applyBattery();
            refresh();
        }
    });
    mipsTimer = new QTimer(this);
    mipsTimer->setInterval(1000);
    connect(mipsTimer, &QTimer::timeout, this, [this] { pollMips(); });
    printerTimer = new QTimer(this);
    connect(printerTimer, &QTimer::timeout, this, [this] {
        printerPoll();
        pollGamepad();
        sendPartnershipAnswer();
        if (frondFirmware::isZaurus(runningDevice) && client.available() && !stopping)
            client.requestBackground(zaurusRemoteState.isEmpty() ? "zaurus-remote-state" : "zaurus-hardware");
    });
    printerTimer->start(1000);
    auto* danaPending = new QLabel(root);
    danaPending->setObjectName("danaPendingPeripherals"); danaPending->setEnabled(false); connectionsLayout->addWidget(danaPending);
    // One row: the card in the slot (opens the picker), its state when the buttons don't say it
    // (Ejected, or why there's no button) and the card's buttons. A linked card held elsewhere
    // shows where it is, and Insert once it is free.
    auto* cardRow = new QVBoxLayout;
    cardPick = button(tr("No card"), "cardPick", true);
    sdStatus = new QLabel(tr("Not known"), root);
    sdStatus->setObjectName("sdState");
    cardRow->addWidget(cardPick);
    cardRow->addWidget(sdStatus);
    sdReinsert = button(tr("Insert"), "sdInsert", true);
    sdExchange = button(tr("Files…"), "sdExchange", true);
    sdEject = button(tr("Eject"), "sdEject", true);
    sdExport = button(tr("Export image"), "sdExport", true);
    sdRetry = button(tr("Try again"), "sdRetry", true);
    for (auto* b : {sdReinsert, sdExchange, sdEject, sdExport, sdRetry}) cardRow->addWidget(b);
    cardLayout->addLayout(cardRow);
    palmWifiCard = button(tr("Insert Palm Wi-Fi Card"), "palmWifiCard", true);
    cardLayout->addWidget(palmWifiCard);
    connect(palmWifiCard, &QPushButton::clicked, this, [this] {
        send(palmWifiInserted ? "sd-wifi-eject" : "sd-wifi-insert");
    });
    auto* linkedRow = new QHBoxLayout;
    linkedState = new QLabel(root);
    linkedState->setObjectName("linkedState");
    linkedInsert = button(tr("Insert"), "linkedInsert", true);
    linkedRow->addWidget(linkedState); linkedRow->addWidget(linkedInsert); linkedRow->addStretch();
    cardLayout->addLayout(linkedRow);
    cardReadOnly = new QCheckBox(tr("Write protected"), root);
    cardReadOnly->setObjectName("cardReadOnly");
    cardLayout->addWidget(cardReadOnly);
    zaurusSdFamilyRow = new QWidget(root);
    auto* sdFamilyLayout = new QHBoxLayout(zaurusSdFamilyRow);
    sdFamilyLayout->setContentsMargins(0, 0, 0, 0);
    auto* sdFamilyLabel = new QLabel(tr("Card type"), zaurusSdFamilyRow);
    zaurusSdFamily = new QComboBox(zaurusSdFamilyRow);
    zaurusSdFamily->setObjectName("zaurusSdFamily");
    zaurusSdFamily->addItem(tr("SD"), "sd");
    zaurusSdFamily->addItem(tr("MMC"), "mmc");
    zaurusSdFamily->setCurrentIndex(-1);
    sdFamilyLabel->setBuddy(zaurusSdFamily);
    sdFamilyLayout->addWidget(sdFamilyLabel);
    sdFamilyLayout->addWidget(zaurusSdFamily, 1);
    cardLayout->addWidget(zaurusSdFamilyRow);
    connect(zaurusSdFamily, qOverload<int>(&QComboBox::activated), this, [this](int index) {
        if (!send("zaurus-sd-family", zaurusSdFamily->itemData(index).toString()))
            zaurusSdFamily->setCurrentIndex(zaurusSdFamily->findData(zaurusSdFamilyState));
    });
    // The second SD slot of a two-slot machine: the same row, under Card 2.
    storage2Heading = new QLabel(tr("Card 2"), root);
    storage2Heading->setObjectName("storage2Heading");
    cardLayout->addWidget(storage2Heading);
    auto* card2Row = new QVBoxLayout;
    card2Pick = button(tr("No card"), "card2Pick", true);
    sd2Status = new QLabel(tr("Not known"), root);
    sd2Status->setObjectName("sd2State");
    card2Row->addWidget(card2Pick);
    card2Row->addWidget(sd2Status);
    sd2Reinsert = button(tr("Insert"), "sd2Insert", true);
    sd2Exchange = button(tr("Files…"), "sd2Exchange", true);
    sd2Eject = button(tr("Eject"), "sd2Eject", true);
    sd2Export = button(tr("Export image"), "sd2Export", true);
    sd2Retry = button(tr("Try again"), "sd2Retry", true);
    for (auto* b : {sd2Reinsert, sd2Exchange, sd2Eject, sd2Export, sd2Retry}) card2Row->addWidget(b);
    cardLayout->addLayout(card2Row);
    auto* linked2Row = new QHBoxLayout;
    linked2State = new QLabel(root);
    linked2State->setObjectName("linked2State");
    linked2Insert = button(tr("Insert"), "linked2Insert", true);
    linked2Row->addWidget(linked2State); linked2Row->addWidget(linked2Insert); linked2Row->addStretch();
    cardLayout->addLayout(linked2Row);
    card2ReadOnly = new QCheckBox(tr("Write protected"), root);
    card2ReadOnly->setObjectName("card2ReadOnly");
    cardLayout->addWidget(card2ReadOnly);
    connect(card2ReadOnly, &QCheckBox::clicked, this, [this](bool on) { send("sd2-read-only", on ? "on" : "off"); });
    for (int n : {0, 1}) {
        connect(n ? card2Pick : cardPick, &QPushButton::clicked, this, [this, n] { pickCard(n); });
        connect(n ? linked2Insert : linkedInsert, &QPushButton::clicked, this, [this, n] {
            if (busy || cardMove.stage != CardMove::None || exchangeStage != ExchangeStage::None) return;
            const auto slot = frondCards::readSlot(runningMachineDir(), n);
            if (slot.link.isEmpty() || present(n)) return;
            cardSlot = n;
            changeCard(slot.link);
        });
        connect(n ? sd2Eject : sdEject, &QPushButton::clicked, this, [this, n] {
            if (QMessageBox::question(this, tr("Eject the card?"), frondFirmware::isZaurus(runningDevice)
                                          ? tr("Unmount the SD card in the Zaurus before ejecting it here.")
                                          : tr("Close any files open on the device first."),
                                      QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes) send(cardCommand("eject", n));
        });
        connect(n ? sd2Reinsert : sdReinsert, &QPushButton::clicked, this, [this, n] { send(cardCommand("reinsert", n)); });
        connect(n ? sd2Exchange : sdExchange, &QPushButton::clicked, this, [this, n] { beginExchange(n); });
        connect(n ? sd2Retry : sdRetry, &QPushButton::clicked, this, [this, n] { send(cardCommand("state", n)); });
    }
    connect(sd2Export, &QPushButton::clicked, this, [this] {
        const bool m68k = frondFirmware::runs68k(runningDevice);
        const auto file = outputFile(tr("Export image"), m68k ? tr("Frond SD cards (*.frondsd)") : tr("SD images (*.img)"),
                                     m68k ? "SD card 2.frondsd" : "SD card 2.img");
        if (file.isEmpty()) return;
        if (!m68k) { send("sd2-export", file); return; }
        if (const auto problem = frondDanaCards::exportProblem(file); !problem.isEmpty()) return failure(problem);
        send("sd2-export", frondCards::quotePath(file));
    });
    connect(sdExport, &QPushButton::clicked, this, [this] {
        // frond-68k exports a card file, which it won't write over.
        if (frondFirmware::runs68k(runningDevice)) {
            const auto file = outputFile(tr("Export image"), memoryStick() ? tr("Memory Stick images (*.frondms)") : tr("Frond SD cards (*.frondsd)"),
                                         memoryStick() ? "Memory Stick.frondms" : "SD card.frondsd");
            if (file.isEmpty()) return;
            if (const auto problem = frondDanaCards::exportProblem(file); !problem.isEmpty()) return failure(problem);
            send(cardCommand("export", 0), frondCards::quotePath(file));
            return;
        }
        // A Memory Stick Pro exports as a raw image; ask the core which kind is in the slot.
        if (memoryStick()) { msExportPending = true; send("ms-type"); return; }
        const auto file = outputFile(tr("Export image"), memoryStick() ? tr("Memory Stick images (*.frondms)") : tr("SD images (*.img)"),
                                     memoryStick() ? "Memory Stick.frondms" : "SD card.img");
        if (!file.isEmpty()) send(cardCommand("export", 0), file);
    });

    zaurusCfPanel = new QWidget(root);
    auto* cfLayout = new QVBoxLayout(zaurusCfPanel);
    cfLayout->setContentsMargins(0, 0, 0, 0);
    cfLayout->addWidget(new QLabel(tr("External CF"), zaurusCfPanel));
    zaurusCfState = new QLabel(zaurusCfPanel);
    zaurusCfState->setObjectName("cfState");
    cfLayout->addWidget(zaurusCfState);
    zaurusEthernet = button(tr("Insert Billionton BIL-10BT Ethernet"), "zaurusEthernet", true);
    zaurusWifi = button(tr("Insert D-Link DCF-660W Wi-Fi"), "zaurusWifi", true);
    zaurusCfReconnect = button(tr("Reconnect CF network card"), "zaurusCfReconnect", true);
    zaurusCfNetworkEject = button(tr("Eject network card"), "zaurusCfNetworkEject", true);
    for (auto* row : {zaurusEthernet, zaurusWifi, zaurusCfReconnect, zaurusCfNetworkEject})
        cfLayout->addWidget(row);
    connect(zaurusEthernet, &QPushButton::clicked, this, [this] { send("zaurus-cf-network", "ethernet"); });
    connect(zaurusWifi, &QPushButton::clicked, this, [this] { send("zaurus-cf-network", "wifi"); });
    connect(zaurusCfReconnect, &QPushButton::clicked, this, [this] { send("zaurus-cf-network", zaurusCfNetwork); });
    connect(zaurusCfNetworkEject, &QPushButton::clicked, this, [this] { send("zaurus-cf-network", "off"); });
    zaurusCfAttach = button(tr("Import image…"), "cfAttach", true);
    zaurusCfReinsert = button(tr("Insert"), "cfReinsert", true);
    zaurusCfEject = button(tr("Eject"), "cfEject", true);
    zaurusCfFiles = button(tr("Files…"), "cfFiles", true);
    zaurusCfExport = button(tr("Export image…"), "cfExport", true);
    zaurusCfRetry = button(tr("Try again"), "cfRetry", true);
    zaurusCfProtect = new QCheckBox(tr("Write protected"), zaurusCfPanel);
    zaurusCfProtect->setObjectName("cfProtect");
    for (auto* row : {zaurusCfAttach, zaurusCfReinsert, zaurusCfEject, zaurusCfFiles, zaurusCfExport, zaurusCfRetry})
        cfLayout->addWidget(row);
    cfLayout->addWidget(zaurusCfProtect);
    cardLayout->addWidget(zaurusCfPanel);
    connect(zaurusCfAttach, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getOpenFileName(this, tr("Import an external CF image"), {}, tr("Disk images (*.img);;All files (*)"));
        if (path.isEmpty() || !client.available() || zaurusCfInserted) return;
        if (zaurusCfPresent && QMessageBox::question(this, tr("Replace the external CF image?"),
                tr("Export the ejected card first if you want to keep it."),
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) return;
        send("cf-insert", path);
    });
    connect(zaurusCfReinsert, &QPushButton::clicked, this, [this] { send("cf-reinsert"); });
    connect(zaurusCfEject, &QPushButton::clicked, this, [this] {
        if (QMessageBox::question(this, tr("Eject the CF card?"), tr("Unmount the CF card in the Zaurus before ejecting it here."),
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes) send("cf-eject");
    });
    connect(zaurusCfFiles, &QPushButton::clicked, this, [this] { beginExchange(compactFlashSlot); });
    connect(zaurusCfExport, &QPushButton::clicked, this, [this] {
        const auto path = outputFile(tr("Export CF image"), tr("Disk images (*.img)"), "CF card.img");
        if (!path.isEmpty()) send("cf-export", path);
    });
    connect(zaurusCfRetry, &QPushButton::clicked, this, [this] {
        send(zaurusCfNetwork.isEmpty() && zaurusCfKnown ? "zaurus-cf-network" : "cf-state");
    });
    connect(zaurusCfProtect, &QCheckBox::clicked, this, [this](bool enabled) { send("cf-protect", enabled ? "on" : "off"); });

    zaurusUsbDrivePanel = new QWidget(root);
    auto* usbDriveLayout = new QVBoxLayout(zaurusUsbDrivePanel);
    usbDriveLayout->setContentsMargins(0, 0, 0, 0);
    usbDriveLayout->addWidget(new QLabel(tr("USB flash drive"), zaurusUsbDrivePanel));
    zaurusUsbDriveState = new QLabel(zaurusUsbDrivePanel);
    usbDriveLayout->addWidget(zaurusUsbDriveState);
    zaurusUsbDriveInsert = button(tr("Insert image…"), "zaurusUsbDriveInsert", true);
    zaurusUsbDriveEject = button(tr("Eject USB drive"), "zaurusUsbDriveEject", true);
    zaurusUsbDriveRetry = button(tr("Try again"), "zaurusUsbDriveRetry", true);
    for (auto* row : {zaurusUsbDriveInsert, zaurusUsbDriveEject, zaurusUsbDriveRetry}) usbDriveLayout->addWidget(row);
    cardLayout->addWidget(zaurusUsbDrivePanel);
    connect(zaurusUsbDriveInsert, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getOpenFileName(this, tr("Insert a USB flash drive image"), {},
                                                       tr("Disk images (*.img);;All files (*)"));
        if (!path.isEmpty()) send("zaurus-usb-host", path);
    });
    connect(zaurusUsbDriveEject, &QPushButton::clicked, this, [this] { send("zaurus-usb-host", "off"); });
    connect(zaurusUsbDriveRetry, &QPushButton::clicked, this, [this] { send("zaurus-usb-host"); });

    portableExport = button(tr("Export portable folder…"), "portableExport", true);
    cardLayout->addWidget(portableExport);
    connect(portableExport, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getSaveFileName(this, tr("New portable folder"), QString(), tr("Portable folder (*)"), nullptr,
                                                       QFileDialog::DontConfirmOverwrite);
        if (!path.isEmpty()) send("export-portable", path);
    });
    auto* cardsButton = new QPushButton(tr("Cards…"), root);
    cardsButton->setObjectName("openCards");
    cardLayout->addWidget(cardsButton);
    // Internal: the RAM databases of every running machine, in the same Files… as a card.
    internalHeading = new QLabel(tr("Internal"), root);
    internalHeading->setObjectName("internalHeading");
    cardLayout->addSpacing(12);
    cardLayout->addWidget(internalHeading);
    internalButton = button(tr("Files…"), "internalFiles", true);
    cardLayout->addWidget(internalButton);
    zaurusPcLinkButton = button(tr("PC Link…"), "zaurusPcLink", true);
    cardLayout->addWidget(zaurusPcLinkButton);
    // A Psion's C: drive backs up to a host folder over the PLP link and restores from one.
    psionBackupButton = button(tr("Back up…"), "psionBackup", true);
    psionRestoreButton = button(tr("Restore…"), "psionRestore", true);
    cardLayout->addWidget(psionBackupButton);
    cardLayout->addWidget(psionRestoreButton);
    connect(psionBackupButton, &QPushButton::clicked, this, [this] { psionBackup(false); });
    connect(psionRestoreButton, &QPushButton::clicked, this, [this] { psionBackup(true); });
    zaurusPcLink = new ZaurusPcLinkDialog(client, this);
    connect(zaurusPcLinkButton, &QPushButton::clicked, zaurusPcLink, &ZaurusPcLinkDialog::browse);
    cardLayout->addStretch();
    connect(internalButton, &QPushButton::clicked, this, &MainWindow::openInternal);
    connect(cardsButton, &QPushButton::clicked, this, [this] { showCards(); });
    connect(cardReadOnly, &QCheckBox::clicked, this, [this](bool on) { send(cardCommand("read-only", 0), on ? "on" : "off"); });

    danaControls = new DanaViewControls(root);
    displayLayout->addWidget(danaControls);
    connect(danaControls, &DanaViewControls::changed, this, [this] { danaView.choose(danaControls->values()); });
    connect(&danaView, &DanaViewController::changed, this, [this] { danaControls->setValues(danaView.values()); refresh(); });
    connect(&danaView, &DanaViewController::error, this, [this](const QString& message) { failure(message); });
    danaView.save = [this](const frondDana::Preferences& view) {
        auto prefs = runningPreferences;
        prefs.danaView = view;
        const auto error = frondSessions::writePreferences(sessionPath, prefs);
        if (error.isEmpty()) runningPreferences = prefs;
        return error;
    };

    auto* displayGrid = new QGridLayout;
    displayLayout->addLayout(displayGrid);
    auto* grid = new QGridLayout;  // the Connections panel
    connectionsLayout->addLayout(grid);
    for (auto* g : {displayGrid, grid}) g->setHorizontalSpacing(12);
    auto label = [&](const QString& text, int row, QGridLayout* into = nullptr) {
        auto* l = new QLabel(text, root);
        if (into) into->addWidget(l, row, 0);
        return l;
    };
    // The control with its port field below it, so both fit the panel's width.
    auto stack = [](QWidget* control, QWidget* port) {
        auto* v = new QVBoxLayout;
        v->setContentsMargins(0, 0, 0, 0); v->setSpacing(4);
        v->addWidget(control); v->addWidget(port);
        return v;
    };
    // One row per device: label, control, and the port beside it. Readout rows hide while empty.
    soundToggle = new QCheckBox(tr("On"), root);
    soundToggle->setObjectName("sound");
    label(tr("Sound"), 1, displayGrid); displayGrid->addWidget(soundToggle, 1, 1, 1, 2);
    headphonesToggle = new QCheckBox(tr("Headphones in"), root);
    headphonesToggle->setObjectName("headphonesIn");
    displayGrid->addWidget(headphonesToggle, 14, 0, 1, 3);
    connect(headphonesToggle, &QCheckBox::clicked, this, [this](bool in) {
        if (!send("headphones", in ? "in" : "out")) refresh();
    });
    zaurusRemoteToggle = new QCheckBox(tr("CE-RH2 remote in"), root);
    zaurusRemoteToggle->setObjectName("zaurusRemote");
    displayGrid->addWidget(zaurusRemoteToggle, 15, 0, 1, 3);
    connect(zaurusRemoteToggle, &QCheckBox::clicked, this, [this](bool in) {
        if (!send("zaurus-remote", in ? "in" : "out")) refresh();
    });
    zaurusRemoteKeys = new QWidget(root);
    auto* remoteLayout = new QGridLayout(zaurusRemoteKeys);
    remoteLayout->setContentsMargins(0, 0, 0, 0);
    displayGrid->addWidget(zaurusRemoteKeys, 16, 0, 1, 3);
    const QPair<QString, QString> remoteKeys[] = {
        {"play", tr("Play / pause")}, {"stop", tr("Stop")},
        {"previous", tr("Previous")}, {"next", tr("Next")},
        {"volume-down", tr("Volume down")}, {"volume-up", tr("Volume up")},
        {"mute", tr("Mute")},
    };
    zaurusRemoteRelease = new QTimer(this);
    zaurusRemoteRelease->setSingleShot(true);
    connect(zaurusRemoteRelease, &QTimer::timeout, this, [this] {
        if (client.running() && !send("zaurus-remote-key", zaurusRemoteKey + " up")) {
            zaurusRemoteRelease->start(100);
            return;
        }
        zaurusRemoteKey.clear();
        refresh();
    });
    int remoteIndex = 0;
    for (const auto& item : remoteKeys) {
        auto* control = new QPushButton(item.second, zaurusRemoteKeys);
        remoteLayout->addWidget(control, remoteIndex / 2, remoteIndex % 2);
        ++remoteIndex;
        connect(control, &QPushButton::clicked, this, [this, key = item.first] {
            if (!zaurusRemoteKey.isEmpty()) return;
            zaurusRemoteKey = key;
            if (!send("zaurus-remote-key", zaurusRemoteKey + " down")) {
                zaurusRemoteKey.clear();
                refresh();
            }
        });
    }
    microphoneToggle = new QCheckBox(tr("On"), root);
    microphoneToggle->setObjectName("microphone");
    microphoneLabel = label(tr("Microphone"), 2, displayGrid); displayGrid->addWidget(microphoneToggle, 2, 1, 1, 2);
    microphoneState = new QLabel(root); displayGrid->addWidget(microphoneState, 3, 1, 1, 2);
    connect(microphoneToggle, &QCheckBox::clicked, this, [this](bool on) {
        send("microphone-mode", on ? "on" : "off");
    });
    auto* camera = new CameraBox(root);
    camera->beforePopup = [this] { fillCamera(); };
    cameraBox = camera;
    cameraBox->setObjectName("camera");
    cameraLabel = label(tr("Camera"), 8, displayGrid); displayGrid->addWidget(cameraBox, 8, 1, 1, 2);
    cameraState = new QLabel(root); cameraState->setObjectName("cameraState"); cameraState->setWordWrap(true);
    displayGrid->addWidget(cameraState, 9, 1, 1, 2);
    fillCamera();
    connect(cameraBox, qOverload<int>(&QComboBox::activated), this, [this](int index) { chooseCamera(index); });
    network = new QComboBox(root);
    network->setObjectName("networkMode");
    fillNetworkModes(false);
    network->setToolTip(tr("Virtual Wi-Fi uses the device's networking stack and a Frond access point. Internet via host forwards a subset of 68k NetLib calls. Changing mode closes connections."));
    connect(network, qOverload<int>(&QComboBox::activated), this, [this](int index) {
        send("network-mode", network->itemData(index).toString());
    });
    networkLabel = label(tr("Network"), 2);
    keyboard = new QCheckBox(tr("Attached"),root);
    keyboard->setObjectName("keyboardAttached");
    keyboard->setToolTip(tr("Needs Palm's Universal Wireless Keyboard driver 1.13 in the device, turned on in Keyboard."));
    connect(keyboard,&QCheckBox::clicked,this,[this](bool attached) { send("keyboard-attach",attached?"on":"off"); });
    keyboardLabel = label(tr("Infrared keyboard"), 3);
    serial = new QComboBox(root);
    serial->setObjectName("serialMode");
    serial->addItem(tr("Off"), "off");
    serial->addItem(tr("Terminal (PTY)"), "pty");
    serial->addItem(tr("Wait for a peer"), "tcp");
    serial->addItem(tr("Sync Manager"), "sync");
    serialPort = new QSpinBox(root);
    serialPort->setObjectName("serialPort");
    serialPort->setRange(1, 65535);
    serialPort->setPrefix(tr("Port "));
    loadSerialSettings();
    serialLabel = label(tr("Serial port"), 4, grid); grid->addLayout(stack(serial, serialPort), 4, 1, 1, 2);
    serialState = new QLabel(root);
    serialState->setObjectName("serialState");
    serialState->setTextInteractionFlags(Qt::TextSelectableByMouse);
    grid->addWidget(serialState, 5, 1, 1, 2);
    // While running, the choice is saved only once the core has opened it.
    auto serialChanged = [this] {
        if (client.running()) {
            if (client.available()) send("serial-mode", serialArgument());
            return;
        }
        refresh();
    };
    connect(serial, qOverload<int>(&QComboBox::activated), this, serialChanged);
    connect(serialPort, &QSpinBox::editingFinished, this, [this, serialChanged] {
        if (serial->currentData() == "tcp") serialChanged();
    });
    showSerial({});
    usb = new QComboBox(root);
    usb->setObjectName("usbMode");
    usb->addItem(tr("Off"), "off");
    usb->addItem(tr("On"), "on");
    usb->addItem(tr("Zaurus Drive (probe)"), "storage-probe");
    usb->addItem(tr("PC Link cable"), "pc-link");
    usb->addItem(tr("Enumeration probe"), "probe");
    usb->addItem(tr("Terminal (PTY)"), "pty");
    usb->addItem(tr("Wait for a peer"), "tcp");
    usb->addItem(tr("Sync Manager"), "sync");
    usb->setToolTip(tr("Plugs the device into a host that moves its HotSync bytes to a PTY or TCP port, for pilot-link and the like."));
    usbPort = new QSpinBox(root);
    usbPort->setObjectName("usbPort");
    usbPort->setRange(1, 65535);
    usbPort->setPrefix(tr("Port "));
    loadUsbSettings();
    usbLabel = label(tr("USB HotSync"), 6, grid); grid->addLayout(stack(usb, usbPort), 6, 1, 1, 2);
    usbState = new QLabel(root);
    usbState->setObjectName("usbState");
    usbState->setTextInteractionFlags(Qt::TextSelectableByMouse);
    grid->addWidget(usbState, 7, 1, 1, 2);
    auto usbChanged = [this] {
        if (client.running()) {
            if (client.available() && usbArgument() != "probe") send("usb-mode", usbArgument());
            return;
        }
        refresh();
    };
    connect(usb, qOverload<int>(&QComboBox::activated), this, usbChanged);
    connect(usbPort, &QSpinBox::editingFinished, this, [this, usbChanged] {
        if (usb->currentData() == "tcp") usbChanged();
    });
    showUsb({});
    irda=new QComboBox(root);irda->setObjectName("irdaMode");
    irda->addItem(tr("Off"),"off");
    irda->addItem(tr("Terminal (PTY)"),"pty");
    irda->addItem(tr("Wait for a peer"),"tcp");
    irda->addItem(tr("Printer"),"printer");
    irda->addItem(tr("Sync Manager"),"sync");
    irda->setToolTip(tr("Pick a connection to beam to another Frond. Pair them in File > Pairing."));
    irdaPort=new QSpinBox(root);irdaPort->setObjectName("irdaPort");
    irdaPort->setRange(1,65535);irdaPort->setPrefix(tr("Port "));loadIrdaSettings();
    label(tr("Infrared beaming"), 8, grid); grid->addLayout(stack(irda, irdaPort), 8, 1, 1, 2);
    irdaState=new QLabel(root);irdaState->setObjectName("irdaState");
    irdaState->setTextInteractionFlags(Qt::TextSelectableByMouse);grid->addWidget(irdaState, 9, 1, 1, 2);
    auto irdaChanged=[this] {
        if(client.running()){
            if (!leavePrinterOk()) { const QSignalBlocker blocked(irda); irda->setCurrentIndex(std::max(0, irda->findData("printer"))); return; }
            // The confirm dialog lets a poll go out, so the switch may have to wait for its reply.
            if(client.available())send("irda-mode",irdaArgument()); else irdaQueued=true;
            return;
        }
        refresh();
    };
    connect(irda,qOverload<int>(&QComboBox::activated),this,irdaChanged);
    connect(irdaPort,&QSpinBox::editingFinished,this,[this,irdaChanged]{if(irda->currentData()=="tcp")irdaChanged();});

    bluetooth = new QComboBox(root);
    bluetooth->setObjectName("bluetoothMode");
    bluetooth->addItem(tr("Off"), "off");
    bluetooth->addItem(tr("This Frond"), "radio");
    bluetooth->addItem(tr("Mobile phone"), "phone");
    bluetooth->addItem(tr("Controller socket"), "socket");
    bluetoothSocket = new QLineEdit(root);
    bluetoothSocket->setObjectName("bluetoothSocket");
    bluetoothSocket->setPlaceholderText(tr("Absolute controller socket path"));
    loadBluetoothSettings();
    bluetoothLabel = label(tr("Bluetooth"), 10, grid); grid->addWidget(bluetooth, 10, 1, 1, 2); grid->addWidget(bluetoothSocket, 11, 0, 1, 3);
    bluetoothState = new QLabel(root); bluetoothState->setObjectName("bluetoothState");
    bluetoothState->setWordWrap(true); bluetoothState->setTextInteractionFlags(Qt::TextSelectableByMouse);
    grid->addWidget(bluetoothState, 12, 1, 1, 2);
    syncSettingsButton = new QPushButton(tr("Sync settings…"), root);
    syncSettingsButton->setObjectName("runningSyncSettings");
    grid->addWidget(syncSettingsButton, 13, 0, 1, 3);
    connect(syncSettingsButton, &QPushButton::clicked, this, [this] { editSyncSettings(sessionPath, this); });
    grid->setColumnStretch(1, 1);
    grid->setColumnMinimumWidth(2, 110);
    for (auto* c : {static_cast<QWidget*>(network), static_cast<QWidget*>(serial), static_cast<QWidget*>(usb), static_cast<QWidget*>(irda),
                    static_cast<QWidget*>(bluetooth)})
        c->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    holdLabel = new QLabel(tr("Hold"), root);
    holdToggle = new QCheckBox(tr("On"), root);
    holdToggle->setObjectName("hold");
    connect(holdToggle, &QCheckBox::clicked, this, [this](bool on) {
        if (frondFirmware::profile(runningDevice).frontend.holdSupported && holdKnown)
            send("hold", on ? "on" : "off");
    });
    // 68k devices: LCD contrast, sent live and kept in the machine settings and the session.
    contrastLabel = label(tr("Contrast"), 0, displayGrid);
    contrast = new QSlider(Qt::Horizontal, root);
    contrast->setObjectName("runningContrast");
    contrast->setRange(0, 100);
    contrast->setPageStep(10);
    contrast->setTracking(false);
    displayGrid->addWidget(contrast, 0, 1, 1, 2);
    runningButtons << contrast;
    connect(contrast, &QSlider::valueChanged, this, [this](int value) {
        if (client.available() && frondFirmware::runs68k(runningDevice) && value != runningPreferences.contrast)
            { contrastPending = true; send("display", "contrast=" + QString::number(value)); }
    });
    // Settings the core changes while it runs. Each is kept in the machine settings first.
    sizeLabel = label(tr("Size"), 3, displayGrid);
    sizeSlider = new QSlider(Qt::Horizontal, root);
    sizeSlider->setObjectName("runningSize");
    sizeSlider->setRange(4, 8);
    sizeSlider->setPageStep(1);
    sizeSlider->setTracking(false);
    displayGrid->addWidget(sizeSlider, 3, 1, 1, 2);
    smoothToggle = new QCheckBox(tr("Smooth pixels"), root);
    smoothToggle->setObjectName("runningSmooth");
    displayGrid->addWidget(smoothToggle, 4, 0, 1, 3);
    mipsToggle = new QCheckBox(tr("Show speed"), root);
    mipsToggle->setObjectName("runningShowMips");
    displayGrid->addWidget(mipsToggle, 8, 0, 1, 3);
    keyboardShow = new QCheckBox(tr("Show keyboard"), root);
    keyboardShow->setObjectName("runningShowKeyboard");
    displayGrid->addWidget(keyboardShow, 5, 0, 1, 3);
    jogLabel = label(tr("Jog controls"), 6, displayGrid);
    jogBox = new QComboBox(root);
    jogBox->setObjectName("runningJogControls");
    for (auto jog : {frondSessions::JogControls::hidden, frondSessions::JogControls::screen, frondSessions::JogControls::keyboard})
        jogBox->addItem(frondSessions::jogControlsLabel(jog, false), int(jog));
    displayGrid->addWidget(jogBox, 6, 1, 1, 2);
    // Row 7 is only for the jog landscape choice.
    jogLandscapeLabel = label(tr("Jog in landscape"), 7, displayGrid);
    jogLandscapeBox = new QComboBox(root);
    jogLandscapeBox->setObjectName("runningJogLandscape");
    for (auto jog : {frondSessions::JogLandscape::hidden, frondSessions::JogLandscape::beside,
                     frondSessions::JogLandscape::under, frondSessions::JogLandscape::over})
        jogLandscapeBox->addItem(frondSessions::jogLandscapeLabel(jog), int(jog));
    displayGrid->addWidget(jogLandscapeBox, 7, 1, 1, 2);
    speedLabel = label(tr("Speed"), 13, displayGrid);
    speedBox = new QComboBox(root);
    speedBox->setObjectName("runningSpeed");
    fillSpeedBox(speedBox, false, "original");
    displayGrid->addWidget(speedBox, 13, 1, 1, 2);
    psionModelLabel = label(tr("Model"), 17, displayGrid);
    psionModelBox = new QComboBox(root);
    psionModelBox->setObjectName("runningPsionModel");
    psionModelBox->addItem(tr("Revo Plus"), QStringLiteral("revo-plus"));
    psionModelBox->addItem(tr("Diamond Mako"), QStringLiteral("mako"));
    psionModelBox->setToolTip(tr("Applies at next start"));
    displayGrid->addWidget(psionModelBox, 17, 1, 1, 2);
    rumbleToggle = new QCheckBox(tr("Rumble"), root);
    rumbleToggle->setObjectName("runningRumble");
    displayGrid->addWidget(rumbleToggle, 18, 0, 1, 3);
    fastAudioToggle = new QCheckBox(tr("Low-latency audio"), root);
    fastAudioToggle->setObjectName("runningFastAudio");
    fastAudioToggle->setToolTip(tr("Applies at next start"));
    displayGrid->addWidget(fastAudioToggle, 19, 0, 1, 3);
    for (auto* w : std::initializer_list<QWidget*>{psionModelBox, rumbleToggle, fastAudioToggle}) runningButtons << w;
    // These only change the machine's settings; the core reads them when it starts.
    auto savedSetting = [this](auto change) {
        auto prefs = runningPreferences;
        change(prefs);
        if (const auto error = frondSessions::writePreferences(sessionPath, prefs); !error.isEmpty()) { liveDisplay({}); return failure(error); }
        runningPreferences = prefs;
    };
    connect(psionModelBox, qOverload<int>(&QComboBox::activated), this, [this, savedSetting] {
        savedSetting([this](auto& prefs) { prefs.mako = psionModelBox->currentData() == "mako"; });
    });
    connect(rumbleToggle, &QCheckBox::clicked, this, [this] {
        liveDisplay("rumble");
        palmHolder->setRumble(runningPreferences.rumble && rumbleCue);
    });
    connect(fastAudioToggle, &QCheckBox::clicked, this, [this, savedSetting](bool on) {
        savedSetting([on](auto& prefs) { prefs.fastAudio = on; });
    });
    batteryLabel = label(tr("Battery"), 10, displayGrid);
    batteryBox = new QComboBox(root);
    batteryBox->setObjectName("runningBattery");
    batteryBox->addItem(tr("Maximum"), "max");
    batteryBox->addItem(tr("Set level"), "level");
    batteryBox->addItem(tr("Host battery"), "host");
    displayGrid->addWidget(batteryBox, 10, 1, 1, 2);
    batteryLevelLabel = label({}, 11, displayGrid);
    batteryLevel = new QSlider(Qt::Horizontal, root);
    batteryLevel->setObjectName("runningBatteryLevel");
    batteryLevel->setRange(0, 100);
    batteryLevel->setPageStep(10);
    batteryLevel->setTracking(false);
    displayGrid->addWidget(batteryLevel, 11, 1, 1, 2);
    batteryCharging = new QCheckBox(tr("Charging"), root);
    batteryCharging->setObjectName("runningBatteryCharging");
    displayGrid->addWidget(batteryCharging, 12, 0, 1, 3);
    connect(batteryBox, qOverload<int>(&QComboBox::activated), this, [this] { batteryChanged(); });
    connect(batteryLevel, &QSlider::valueChanged, this, [this] { batteryChanged(); });
    connect(batteryLevel, &QSlider::sliderMoved, this, [this](int value) { batteryLevelLabel->setText(tr("Level: %1").arg(value)); });
    connect(batteryCharging, &QCheckBox::clicked, this, [this] { batteryChanged(); });
    batteryTimer = new QTimer(this);
    connect(batteryTimer, &QTimer::timeout, this, [this] { batteryTick(); });
    hostWatcher = new QFutureWatcher<frondBattery::HostState>(this);
    connect(hostWatcher, &QFutureWatcher<frondBattery::HostState>::finished, this, [this] {
        hostBattery = hostWatcher->result();
        applyBattery();
    });
    for (auto* w : std::initializer_list<QWidget*>{sizeSlider, smoothToggle, mipsToggle, keyboardShow, jogBox, jogLandscapeBox, speedBox}) runningButtons << w;
    connect(sizeSlider, &QSlider::valueChanged, this, [this](int value) { liveDisplay("size"); (void)value; });
    connect(smoothToggle, &QCheckBox::clicked, this, [this] { liveDisplay("smooth"); });
    connect(mipsToggle, &QCheckBox::clicked, this, [this] { liveDisplay("mips"); });
    connect(keyboardShow, &QCheckBox::clicked, this, [this] { liveDisplay("keyboard"); });
    connect(jogBox, qOverload<int>(&QComboBox::activated), this, [this] { liveDisplay("jog"); });
    connect(jogLandscapeBox, qOverload<int>(&QComboBox::activated), this, [this] { liveDisplay("jogLandscape"); });
    connect(speedBox, qOverload<int>(&QComboBox::activated), this, [this] { liveDisplay("speed"); });
    auto* reset = button(tr("Reset"), "reset");
    resetButton = reset;
    auto* rotate = button(tr("Rotate"), "rotate");
    rotateButton = rotate;
    cradleToggle = new QCheckBox(tr("Cradle attached"), root);
    cradleToggle->setObjectName("cradleAttached");
    connectionsLayout->addWidget(cradleToggle, 0, Qt::AlignLeft);
    connect(cradleToggle, &QCheckBox::clicked, this, [this](bool attached) {
        if (!send("cradle", attached ? "attached" : "detached")) refresh();
    });
    hotSyncButton = button(tr("HotSync"), "hotsync");
    displayLayout->addWidget(rotate, 0, Qt::AlignLeft);
    zaurusLidLabel = new QLabel(tr("Lid"), root);
    zaurusLid = new QComboBox(root);
    zaurusLid->setObjectName("zaurusLid");
    zaurusLid->addItem(tr("Open"), "open");
    zaurusLid->addItem(tr("Closed"), "closed");
    zaurusLid->addItem(tr("Folded portrait"), "folded");
    zaurusLid->setCurrentIndex(-1);
    zaurusLidLabel->setBuddy(zaurusLid);
    displayLayout->addWidget(zaurusLidLabel);
    displayLayout->addWidget(zaurusLid);
    zaurusBatteryDoor = new QCheckBox(tr("Battery door locked"), root);
    zaurusBatteryDoor->setObjectName("zaurusBatteryDoor");
    displayLayout->addWidget(zaurusBatteryDoor);
    connect(zaurusLid, qOverload<int>(&QComboBox::activated), this, [this](int i) {
        send("zaurus-lid", zaurusLid->itemData(i).toString());
    });
    connect(zaurusBatteryDoor, &QCheckBox::clicked, this, [this](bool locked) {
        send("zaurus-battery-door", locked ? "locked" : "unlocked");
    });
    displayLayout->addStretch();
    connectionsLayout->addWidget(hotSyncButton, 0, Qt::AlignLeft);
    auto* pair = new QPushButton(tr("Pair with another Frond…"), root);
    pair->setObjectName("pairWith");
    connectionsLayout->addWidget(pair, 0, Qt::AlignLeft);
    connectionsLayout->addStretch();
    // The side panels have a fixed width: lists shrink to it and readouts wrap instead of running off the right.
    // The USB port list keeps its own sizing, so "Wi-Fi adapter" isn't cut off.
    for (auto* box : panels->findChildren<QComboBox*>()) {
        if (box->objectName() == "usbPortChoice") continue;
        box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        box->setMinimumContentsLength(6);
    }
    for (auto* readout : {microphoneState, serialState, usbState, irdaState, danaPending}) readout->setWordWrap(true);
    connect(pair, &QPushButton::clicked, this, &MainWindow::showConnections);
    connect(hotSyncButton, &QPushButton::clicked, this, [this] { send("hotsync"); });
    connect(reset, &QPushButton::clicked, this, [this] {
        if (QMessageBox::question(this, tr("Reset"), tr("Reset the %1 now?").arg(deviceLabel())) == QMessageBox::Yes) send("reset");
    });
    connect(rotate, &QPushButton::clicked, this, [this] { send("rotate"); });
    connect(soundToggle, &QCheckBox::clicked, this, [this](bool enabled) {
        if (!frondFirmware::capabilities(runningDevice).sound) return;
        auto prefs = runningPreferences;
        prefs.audio = enabled;
        const auto error = frondSessions::writePreferences(sessionPath, prefs);
        if (!error.isEmpty()) {
            soundToggle->setChecked(runningPreferences.audio);
            return failure(error);
        }
        runningPreferences = prefs;
        send(enabled ? "audio-on" : "audio-off");
    });

    auto* saveButton = button(tr("Save"), "save");
    auto* copyButton = button(tr("Save a copy…"), "saveCopy");
    auto* logButton = button(tr("Emulator log"), "emulatorLog", true);
    auto* hardReset = button(tr("Hard reset"), "hardReset");
    this->saveButton = saveButton; saveCopyButton = copyButton; this->logButton = logButton; hardResetButton = hardReset;
        connect(saveButton, &QPushButton::clicked, this, [this] { save(); });
    connect(hardReset, &QPushButton::clicked, this, [this] {
        QMessageBox box(QMessageBox::Warning, tr("Hard reset"), tr("Erase everything on the %1?").arg(deviceLabel()),
                        QMessageBox::NoButton, this);
        auto* erase = box.addButton(tr("Erase"), QMessageBox::DestructiveRole);
        auto* saveFirst = box.addButton(tr("Save first"), QMessageBox::AcceptRole);
        box.setDefaultButton(box.addButton(QMessageBox::Cancel));
        box.exec();
        if (box.clickedButton() == erase) send("hard-reset");
        else if (box.clickedButton() == saveFirst) {
            // Erases once the working copy saves; a failed save leaves the Palm as it is.
            save();
            hardResetAfterSave = !savingPath.isEmpty();
        }
    });
    connect(copyButton, &QPushButton::clicked, this, [this] { save(true); });
    auto* logDialog = new QDialog(this);
    logDialog->setWindowTitle(tr("Emulator log")); logDialog->resize(700, 400);
    auto* logLayout = new QVBoxLayout(logDialog);
    log = new QPlainTextEdit(logDialog); log->setObjectName("logText"); log->setReadOnly(true); log->setMaximumBlockCount(1000);
    logLayout->addWidget(log);
    connect(logButton, &QPushButton::clicked, logDialog, &QWidget::show);
    // This Frond and connections: the hub listens for the core first, then the core is pointed at it.
    auto bluetoothChanged = [this] {
        if (!client.running()) { refresh(); return; }
        if (!bluetoothViaHub()) {
            const auto argument = bluetoothArgument();
            if (argument == bluetoothCore) { attachBluetooth(); return; }
            if (client.available() && send("bluetooth-mode", argument)) bluetoothSent = argument;
            return;
        }
        attachBluetooth();
        if (bluetoothCore == bluetoothArgument()) {
            bluetoothCoreChoice = runningPreferences.bluetooth = bluetoothChoice();
            savePeripherals();
        } else applyBluetoothLink();
        refresh();
    };
    connect(bluetooth, qOverload<int>(&QComboBox::activated), this, bluetoothChanged);
    connect(bluetoothSocket, &QLineEdit::editingFinished, this, [this, bluetoothChanged] {
        if (bluetooth->currentData() == "socket") bluetoothChanged();
    });

    stopButton = new QPushButton(tr("Save and Stop"), root);
    stopButton->setObjectName("stop");
    forceButton = new QPushButton(tr("Force Stop…"), root);
    forceButton->setObjectName("forceStop");
    forceButton->hide();
    setCentralWidget(outer);
    setAcceptDrops(true);
    connect(panels, &PanelHost::aboutToChange, this, [this](int page) {
        if (embedded && page >= 0 && !panelWasOpen && !isMaximized() && !isFullScreen()) baseWidth = width();
    });
    connect(panels, &PanelHost::changed, this, &MainWindow::panelChanged);
    // The same keys the Palm window sends back as shortcut events; Quit is the File menu's.
    for (const auto& key : runningRules::shortcutKeys()) {
        if (key.what == runningRules::Shortcut::Quit) continue;
        auto* shortcut = new QShortcut(QKeySequence(QString::fromLatin1(key.keys)), this);
        connect(shortcut, &QShortcut::activated, this, [this, what = key.what] { runShortcut(what); });
    }
    connect(&client, &DesktopClient::pointerPressed, this, [this](quint32 time) {
        if (!QApplication::activePopupWidget() && !QApplication::activeModalWidget()) palmHolder->focusPalm(time);
    });
    connect(&client, &DesktopClient::shortcut, this, [this](const QString& name) {
        // A dialog in front owns the keys.
        if (const auto what = runningRules::shortcutFor(name); what && !QApplication::activeModalWidget()) runShortcut(*what);
    });
    connect(stopButton, &QPushButton::clicked, this, [this] { stop(false); });
    connect(forceButton, &QPushButton::clicked, this, [this] {
        if (QMessageBox::warning(this, tr("Force Stop"), tr("Stop without saving? Changes since the last save will be lost."),
                                 QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Discard) {
            allowClose = closeAfterStop; client.forceStop();
        }
    });
    runningBar = new RunningBar(this);
    addToolBar(Qt::TopToolBarArea, runningBar);
    runningBar->installEventFilter(this);
    connect(runningBar, &RunningBar::chosen, this, &MainWindow::barChosen);
    connect(runningBar->menu(), &QMenu::aboutToShow, this, [this] { pollGamepad(); });
    connect(runningBar, &RunningBar::pressed, this, &MainWindow::barPressed);
    connect(runningBar, &RunningBar::recordHeld, this, [this](bool down) { voiceWanted = down; sendVoiceKey(); });
    connect(runningBar, &RunningBar::networkChosen, this, [this](const QString& mode) {
        if (const auto index = network->findData(mode); index >= 0 && network->isEnabled()) { network->setCurrentIndex(index); emit network->activated(index); }
    });
    auto* file = menuBar()->addMenu(tr("&File"));
    importAction = file->addAction(tr("&Import session…"), this, &MainWindow::importSessionDialog);
    importAction->setShortcut(QKeySequence::Open);
    file->addAction(tr("C&ards…"), this, [this] { showCards(); })->setObjectName("cardsAction");
    file->addAction(tr("Sync Manager…"), this, &MainWindow::showSyncManager)->setObjectName("syncManagerAction");
    file->addAction(tr("&Pairing…"), this, &MainWindow::showConnections)->setObjectName("connectionsAction");
    file->addAction(tr("&Firmware…"), this, [this] { showFirmware(); });
    file->addAction(tr("&Settings…"), this, [this] { settingsDialog->exec(); });
    file->addSeparator();
    file->addAction(tr("&Quit"), QKeySequence::Quit, this, &QWidget::close);
    auto* help = menuBar()->addMenu(tr("&Help"));
    helpMenu = help;
    help->addAction(tr("Hardware &Keyboard Controls"), this, [this] {
        QMessageBox::information(this, tr("Hardware Keyboard Controls"),
            tr("With the device window focused and the infrared keyboard detached:\n\n"
               "Arrow keys: five-way navigation\nEnter: centre select\n"
               "F1: Home\nF2: Calendar\nF3: Contacts\nF4: Web\n"
               "On the Tungsten E2 and E3, F1 to F4 are Calendar, Contacts, Tasks and Note Pad.\n"
               "On the Zire 72, F1 to F4 are Calendar, Contacts, Music and Camera, and F5 is the side voice button.\n"
               "On the Zire 31, F1 and F2 are Calendar and Contacts.\n"
               "On the Sony CLIÉ TG50, F1 to F4 are Date Book, Address, To Do and Memo Pad, F5 is the voice button, F6 is Home, and left and right Alt are Blue and Red.\n"
               "On the Sony CLIÉ T415, F1 to F4 are Date Book, Address, To Do and Memo Pad, Page Up and Page Down turn the Jog Dial, End presses it, and Home is the Jog Dial's Back.\n"
               "On the Tapwave Zodiac, the arrow keys push the stick, Enter and F10 press its centre, F1 to F4 are the Action buttons (bottom, right, left, top), F6 is Home, F7 is Function, and F8 and F9 are the left and right triggers.\n"
               "On the HP iPAQ rx1950, F5 is the record button.\n"
               "Escape: Power, on devices with a power key in the button bar, except the de-NVFS E2\n\n"
               "Shortcuts, in the device window and in this one:\n"
               "Ctrl+S: Save. Ctrl+Shift+S: Save a copy. Ctrl+W: Save and Stop. Ctrl+I: Install.\n"
               "Ctrl+1 to Ctrl+4: Applications, Card, Display and Connections panels.\n"
               "Ctrl+M: Sound on or off. Ctrl+B: Hide or show the bar. Ctrl+L: Emulator log. Ctrl+R: Reset.\n"
               "F12: Screenshot. Ctrl+Q: Quit.\n"
               "With the infrared keyboard attached, the Ctrl keys go to the device and only F12 is a shortcut.\n\n"
               "Palm OS button assignments may change what the application buttons do."));
    });
    help->addAction(tr("&About Frond"), this, [this] {
        QMessageBox box(QMessageBox::NoIcon, tr("About Frond"),
            tr("<p><b>Frond %1</b><br>A Palm OS emulator.</p>"
               "<p>Copyright Frond, CloudpilotEmu and uARM authors.<br>"
               "GPL-3.0-or-later, with no warranty.</p>"
               "<p><a href=\"https://github.com/roge-rm/frond\">github.com/roge-rm/frond</a></p>")
                .arg(QStringLiteral(FROND_VERSION)), QMessageBox::Close, this);
        box.setTextFormat(Qt::RichText);
        box.setTextInteractionFlags(Qt::TextBrowserInteraction);
        auto* licences = box.addButton(tr("Licences"), QMessageBox::ActionRole);
        // Any button closes the box, so the licences open from here and the box comes back.
        do box.exec(); while (box.clickedButton() == licences && (showLicences(this), true));
    });
    help->addSeparator();
    auto* bench = help->addMenu(tr("Frond&Bench"));
    bench->menuAction()->setObjectName("frondBenchMenu");
    installBenchAction = bench->addAction(tr("&Install on This Device"), this, &MainWindow::installFrondBench);
    installBenchAction->setObjectName("installFrondBenchAction");
    saveBenchAction = bench->addAction(tr("&Save FrondBench.prc…"), this, [this] {
        const auto path = QFileDialog::getSaveFileName(this, tr("Save FrondBench.prc"), QDir::home().filePath("FrondBench.prc"), tr("Palm applications (*.prc)"));
        if (!path.isEmpty() && !saveFrondBench(path)) failure(tr("Couldn't save the file."));
    });
    saveBenchAction->setObjectName("saveFrondBenchAction");
    connect(&client, &DesktopClient::diagnostic, this, [this](const QString& text) {
        log->moveCursor(QTextCursor::End); log->insertPlainText(text);
    });
    connect(&client, &DesktopClient::error, this, [this](const QString& message) {
        zaurusPcLink->machineStopped();
        installQueue.clear(); installTotal = 0; installFailed.clear(); installHint = 0;
        // The end of the emulator log, since the log button goes away when the core stops.
        auto lines = log->toPlainText().split('\n');
        while (!lines.isEmpty() && lines.last().trimmed().isEmpty()) lines.removeLast();
        const auto details = lines.mid(qMax(0, int(lines.size()) - 40)).join('\n');
        auto refused = runningRules::machineStopText(details);
        if (refused.isEmpty()) refused = frondSessions::refusal(details);
        if (refused.isEmpty()) refused = frondSessions::romRefusal(details);
        failure(refused.isEmpty() ? message : refused, details);
    });
    connect(&client, &DesktopClient::stalled, this, [this] {
        if (zaurusPcLink->isVisible()) zaurusPcLink->reject();
        forceButton->show(); runningBar->setForceStop(true); notify(tr("The emulator is not responding. Waiting for it to finish…"), 0);
    });
    connect(&client, &DesktopClient::started, this, [this] {
        microphoneArmed = false; microphoneState->clear();
        fillCamera(); showCamera("pattern");
        busy = false; hardResetAfterSave = false;
        frondSessions::touchWork(sessionPath);
        notify(tr("Running. Your session will be saved when you close Frond.")); refresh();
        if (stopping) save();
        else send("device-state");
    });
    connect(&client, &DesktopClient::finished, this, [this] {
        zaurusPcLink->machineStopped();
        zaurusRemoteRelease->stop();
        zaurusRemoteKey.clear();
        syncMachineId.clear(); syncMachineError.clear(); syncRunning = false; voiceWanted = voiceSent = false;
        askPartnership(false);
        if (exchangeDialog) exchangeDialog->reject();
        else endExchange();
        if (cardProgress) { cardProgress->hide(); cardProgress->deleteLater(); cardProgress = nullptr; }
        irSyncWorks = true; irSyncStartupPending = false;
        holdKnown = holdOn = irdaQueued = false; gamepadState.clear(); cradleSetting.clear(); cradleStartupPending = false; showCamera("pattern");
        mipsTimer->stop();
        batteryTimer->stop();
        palmHolder->release(); embedded = embedWanted = embedTried = panelWasOpen = fitOffPending = showPending = false;
        appsStale = false; deleteApp = {}; knownDatabases.clear(); appsPanel->setDatabases({});
        if (internalFiles) internalFiles->close();
        internalJob = {}; internalListWanted = false;
        microphoneArmed = false; microphoneState->clear();
        installQueue.clear(); installTotal = 0; installFailed.clear(); installHint = 0;
        busy = false; stopping = false; hardResetAfterSave = false; cardPresent = cardInserted = false;
        zaurusCfKnown = zaurusCfPresent = zaurusCfInserted = zaurusCfProtectKnown = false;
        zaurusInstallSlot.clear();
        zaurusSdFamilyState.clear();
        zaurusCfNetwork.clear();
        zaurusCfNetworkStatus.clear();
        zaurusUsbDriveKnown = zaurusUsbDriveAttached = zaurusUsbDriveStartup = false;
        zaurusSdFamily->setCurrentIndex(-1);
        card2Present = card2Inserted = sd2Known = secondStartPending = firstStartPending = false; cardSlot = 0; startCards.clear(); runningDevice = frondFirmware::Device::tx;
        copyLock.reset(); savingPath.clear();
        frondSessions::removeStaging(copyStaging); copyStaging.clear(); pendingCopy.clear();
        // A linked card goes back to the drawer once the final save is in, under the session lock.
        if (finalSaved && sessionLock)
            if (const auto error = frondCards::releaseAtClose(sessionFolder(), frondSessions::machineDirOf(sessionPath)); !error.isEmpty())
                log->appendPlainText(error);
        finalSaved = false; linkedWatcher.reset(); linkedWatcherId.clear(); linkedHolder.clear(); cardMove = {};
    linked2Watcher.reset(); linked2WatcherId.clear(); cardSlot = 0; secondStartPending = false;
        palmWifiInserted = false;
        sdKnown = protectionKnown = protection2Known = protectionStartPending = protection2StartPending = false; showSerial({}); link.setSticky("serial", {}); serialLinkText.clear(); loadSerialSettings(); showUsb({}); loadUsbSettings(); showIrda({}); link.setSticky("ir", {}); irdaLinkText.clear(); loadIrdaSettings(); showBluetooth({}); link.setSticky("bt", {}); bluetoothAttach = {}; bluetoothListening = false; bluetoothLinkText.clear(); bluetoothCore = bluetoothCoreChoice = "off"; bluetoothSent.clear(); loadBluetoothSettings(); sessionLock.reset(); forceButton->hide(); runningBar->setForceStop(false); refreshSessions();
        refresh();
        // The machine's card is free for Files and the rest once its lock is gone.
        if (cardsWindow) cardsWindow->refresh();
        if (closeAfterStop) { allowClose = true; close(); }
        else notify(tr("Stopped."));
    });
    connect(&client, &DesktopClient::closeRequested, this, [this] { stop(false); });
    connect(&client, &DesktopClient::microphoneState, this, [this](const QString& state) {
        microphoneArmed = state == "on";
        microphoneState->setText(state.startsWith("off ") ? state.mid(4) : QString());
        refresh();
    });
    connect(&client, &DesktopClient::cameraState, this, [this](const QString& state) { showCamera(state); refresh(); });
    connect(&client, &DesktopClient::serialState, this, [this](const QString& state) { showSerial(state); });
    connect(&client, &DesktopClient::usbState, this, [this](const QString& state) { showUsb(state); });
    connect(&client, &DesktopClient::syncState, this, &MainWindow::showSyncStatus);
    connect(&client, &DesktopClient::bluetoothState, this, &MainWindow::showBluetooth);
    connect(&client, &DesktopClient::rumbleState, this, [this](bool on) { rumbleCue = on; palmHolder->setRumble(on && runningPreferences.rumble); });
    connect(&client,&DesktopClient::infraredState,this,[this](const QString& state){showIrda(state);});
    // A Bluetooth switch waiting for the core to be free goes once the current request is done.
    connect(&client, &DesktopClient::result, this, [this] { QTimer::singleShot(0, this, [this] {
        applyBluetoothLink();
        if (irdaQueued && client.running() && !stopping && client.available()) { irdaQueued = false; send("irda-mode", irdaArgument()); }
        if (!controllerMapUnsent.isEmpty() && client.running() && !stopping && client.available() &&
            send("controller-map", controllerMapUnsent)) controllerMapUnsent.clear();
        sendAppActive();
    }); });
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        appActiveUnsent = state == Qt::ApplicationActive ? "on" : "off";
        sendAppActive();
    });
    connect(&link, &LinkClient::message, this, [this](const QJsonObject& m) {
        const auto type = m.value("type").toString();
        if (type == "ir") showIrdaLink(m);
        else if (type == "serial") showSerialLink(m);
        else if (type == "bt") showBluetoothLink(m);
        else if (type == "state") refreshIrdaChoices();
    });
    storeWatcher = new QFileSystemWatcher(this);
    if (QDir().mkpath(frondLink::storeFolder())) storeWatcher->addPath(frondLink::storeFolder());
    connect(storeWatcher, &QFileSystemWatcher::directoryChanged, this, [this] { refreshIrdaChoices(); });
    connect(&client, &DesktopClient::cardState, this, [this](const QString& state) {
        if (state != "inserted") return;
        sdKnown = cardPresent = cardInserted = true;
        refresh();
    });
    connect(&client, &DesktopClient::sdProgress, this, [this](qint64 done, qint64 total) {
        if (cardProgress && total > 0) cardProgress->setValue(int(done * 1000 / total));
    });
    connect(&client, &DesktopClient::result, this, [this](const QString& command, bool ok, const QString& code, const QString& message) {
        if (client.property("danaCardRequest").toString()==command) return;
        // While stopping, a result that leaves the request slot free goes on to the save, whichever branch takes it.
        // The save and quit results lead the stop on themselves, as do a Files exchange and a card move.
        const auto saveWhenFree = qScopeGuard([this, command] {
            if (stopping && command != "save" && command != "quit" && client.running() && client.available() &&
                exchangeStage == ExchangeStage::None && cardMove.stage == CardMove::None)
                save();
        });
        if (command.startsWith("zaurus-pc-link-")) {
            zaurusPcLink->reply(command, ok, code, message);
            forceButton->hide();
            runningBar->setForceStop(false);
            return;
        }
        if (stopping) zaurusPcLink->pump();
        if (command == "dana-view" || command == "dana-view-state") {
            forceButton->hide(); refresh();
            if (stopping && exchangeStage == ExchangeStage::None) save();
            return;
        }
        if (cardProgress) { cardProgress->hide(); cardProgress->deleteLater(); cardProgress = nullptr; }
        busy = false; forceButton->hide(); runningBar->setForceStop(false); refresh();
        QTimer::singleShot(0, this, [this] {
            if (internalListWanted) listInternal();
            if (appsStale) listApps();
            sendPartnershipAnswer();
        });
        // The answer is the map the core now uses, already saved; nothing to show.
        if (command == "controller-map" || command == "rumble") {
            if (!ok) log->appendPlainText(command + ": " + message);
            if (stopping) save();
            return;
        }
        if (command == "sync-start" || command == "activesync-start") {
            if (stopping) { save(); return; }
            if (ok) { if (!syncRunning) notify(message, 0); }
            else { log->appendPlainText(command + ": " + message); notify(message, 8000); }
            return;
        }
        if (command == "irda-sync-support") {
            const bool startup = irSyncStartupPending;
            irSyncStartupPending = false;
            // An older core without the command takes it as it always did.
            irSyncWorks = !ok || message != "no";
            if (irSyncWorks) irSyncRefused.remove(sessionPath); else irSyncRefused.insert(sessionPath);
            refresh();
            if (stopping) save();
            else if (startup) afterIrSync();
            return;
        }
        if (command == "cradle-setting") {
            const bool startup = cradleStartupPending;
            cradleStartupPending = false;
            showCradle(ok ? message : QString());
            if (stopping) save();
            else if (startup) afterCradle();
            return;
        }
        if (command == "zaurus-sd-family") {
            const bool initial = zaurusSdFamilyState.isEmpty();
            if (ok && zaurusSdFamily->findData(message) >= 0) zaurusSdFamilyState = message;
            else if (!initial && !stopping) failure(message);
            zaurusSdFamily->setCurrentIndex(zaurusSdFamily->findData(zaurusSdFamilyState));
            refresh();
            if (initial && !stopping) {
                zaurusUsbDriveStartup = send("zaurus-usb-host");
                if (!zaurusUsbDriveStartup) send("network-state");
            }
            return;
        }
        if (command == "zaurus-cf-network") {
            const bool initial = zaurusCfNetwork.isEmpty();
            if (ok) {
                zaurusCfNetwork = message.section(' ', 0, 0);
                zaurusCfNetworkStatus = message.section(' ', 1, 1);
            } else if (!stopping) failure(message);
            refresh();
            if (!stopping) {
                if (initial && !zaurusCfKnown) send("cf-state");
                else if (!zaurusUsbDriveKnown) send("zaurus-usb-host");
            }
            return;
        }
        if (command == "zaurus-usb-host") {
            if (ok) {
                zaurusUsbDriveKnown = message == "off" || message.startsWith("drive ");
                zaurusUsbDriveAttached = message.startsWith("drive ");
            } else if (!stopping && !zaurusUsbDriveStartup) failure(message);
            refresh();
            if (zaurusUsbDriveStartup) {
                zaurusUsbDriveStartup = false;
                if (!stopping) send("network-state");
            }
            return;
        }
        if (command == "zaurus-remote-key" && !zaurusRemoteKey.isEmpty())
            zaurusRemoteRelease->start(ok ? 400 : 0);
        if (command == "zaurus-lid" || command == "zaurus-battery-door") {
            if (ok) showZaurusHardware(message);
            else failure(message);
            if (stopping) save();
            return;
        }
        if (command == "db-list") { databasesReply(ok, code, message); return; }
        if (command == "psion-files") { psionFilesReply(ok, message); return; }
        // The reply carries the sync's result.
        if (command == "psion-sync") {
            if (stopping) return;
            if (ok) notify(tr("Sync complete: %1").arg(message), 10000);
            else if (code == "cancelled") notify(tr("Cancelled."));
            else { log->appendPlainText(tr("Sync failed: %1").arg(message)); notify(tr("Sync failed: %1").arg(message), 10000); }
            if (syncWindow && !QApplication::activeModalWidget()) syncWindow->refresh();
            return;
        }
        if (command == "psion-backup" || command == "psion-restore") {
            if (stopping) return;
            if (ok) notify(command == "psion-backup" ? tr("C: backed up.") : tr("C: restored."));
            else if (code == "cancelled") notify(tr("Cancelled."));
            else failure(message);
            return;
        }
        if (command == "winmo-apps") {
            if (!ok) appsPanel->showInstalledPrograms(false, message);
            return;
        }
        if (command == "wifi-module-state") {
            if (ok) printerPanel->setModuleReadout(frondPrint::moduleReadout(message, printerPanel->moduleOn()));
            return;
        }
        // At start the machine's USB port choice goes to the core, then the panel shows what the core has.
        if (usbPortStart && (command == "usb-port" || command == "usb-port-state")) {
            if (stopping) { usbPortStart = usbPortResync = false; save(); return; }
            if (command == "usb-port") {
                if (!ok) failure(message);
                usbPortResync = true;
                if (send("usb-port-state")) return;
                usbPortResync = false;
            } else usbPortReply(false, message);
            usbPortStart = false;
            // The Dana's start ends here: Add device's cards go in now.
            if (!startCards.isEmpty() && putInStartCard()) return;
            notify(tr("Running. Sessions save automatically on close."));
            return;
        }
        if (command == "usb-port-state" || (command == "usb-port" && ok)) {
            usbPortReply(command == "usb-port", message);
            if (stopping && command == "usb-port") save();
            return;
        }
        if (command == "usb-port") {
            // The core keeps what it had; ask it which that is.
            if (stopping) { save(); return; }
            failure(message);
            usbPortResync = true;
            send("usb-port-state");
            return;
        }
        if (command == "irprinter") {
            printerResult(irPrint, ok, message);
            if (stopping) save();
            return;
        }
        if (command == "printer") {
            const bool chain = printerResult(usbPrint, ok, message);
            if (stopping) { save(); return; }
            if (chain) {
                // A failed attach has already asked for the state.
                usbPortStart = true;
                if (usbPortResync) return;
                usbPortResync = true;
                if (send("usb-port-state")) return;
                usbPortStart = usbPortResync = false;
                if (!startCards.isEmpty() && putInStartCard()) return;
                notify(tr("Running. Sessions save automatically on close."));
            }
            else if (!busy) notify(QString());
            return;
        }
        if (command == "keyboard-grab") return;
        if (command == "window-id") {
            embedReply(ok, message);
            // The core's window started hidden for the embedding; without it the core shows it.
            if (!embedded && !stopping && send("window-show")) {
                showPending = true;
                return;
            }
            afterEmbedding();
            return;
        }
        if (command == "window-show" && showPending) {
            showPending = false;
            if (!ok) log->appendPlainText(command + ": " + message);
            afterEmbedding();
            return;
        }
        if (command == "display" && fitOffPending) {
            fitOffPending = false;
            if (!ok) log->appendPlainText(command + ": " + message);
            if (stopping) save();
            else afterDevice();
            return;
        }
        if (deleteApp.active && !stopping && command == "delete-db") { deleteReply(ok, message); return; }
        if (command == "input-replay") {
            replayFiles.reset();
            const bool rearm = ok && replayMicrophone;
            replayMicrophone = false;
            if (ok) {
                if (replayKind == "screenshot") notify(tr("Screenshot saved: %1").arg(replayShot));
                if (rearm) send("microphone-mode", "on");
                return;
            }
        }
        if (command == "zaurus-install" && installTotal > 0) {
            if (ok && QFileInfo::exists(sessionPath)) {
                settings.setValue("lastSession", sessionPath);
                QFile::remove(frondSessions::markerPath(sessionPath));
                QFile::remove(frondSessions::workPath(sessionPath));
            }
            if (installResult(ok, code, message)) return;
            if (ok && !stopping) notify(tr("Packages queued. Insert the card and open Add/Remove Software on the Zaurus."));
            else if (code == "cancelled" && !stopping) notify(tr("Cancelled."));
            return;
        }
        if (command == "install") appsStale = true;
        if (internalJob.active && !stopping && (command == "install" || command == "export-db" || command == "delete-db" ||
                                                command == "psion-put" || command == "psion-get" || command == "psion-mkdir" ||
                                                command == "psion-delete" || command == "psion-rename")) {
            internalReply(ok, message, code == "cancelled");
            return;
        }
        // Windows CE: install takes the SD card out and puts it back, so once the last file is done the core is
        // asked where the card is now. One request at a time, so not while the batch goes on.
        if ((command == "install" || command == "install-copy") && frondFirmware::installsToCard(runningDevice)) {
            if (installTotal > 0 && installResult(ok, code, message)) {
                if (installTotal == 0 && !stopping) send(cardCommand("state"));
                return;
            }
            if (stopping) return;
            if (!ok && code != "cancelled") failure(message);
            else if (ok) notify(message);
            send(cardCommand("state"));
            return;
        }
        if ((command == "install" || command == "install-copy") && installTotal > 0 && installResult(ok, code, message)) return;
        if (!ok && cardMove.stage != CardMove::None) { cardMoveFailed(command, message); return; }
        if (!ok && exchangeStage != ExchangeStage::None) { exchangeResult(false, message); return; }
        if (!ok) {
            if (code == "cancelled" && !stopping) { notify(tr("Cancelled.")); return; }
            if (command == "save") { copyLock.reset(); pendingCopy.clear(); frondSessions::removeStaging(copyStaging); copyStaging.clear(); }
            hardResetAfterSave = false;
            log->appendPlainText(command + ": " + message);
            if (command == "hold-state" || command == "hold") { holdKnown = false; refresh(); }
            if (command == "sd-state" || command == "ms-state") sdKnown = false;
            if (command == "sd2-state") sd2Known = false;
            if (command == "cf-state") zaurusCfKnown = false;
            if (command == "cf-protect" || command == "cf-protection") zaurusCfProtectKnown = false;
            if (command.startsWith("cf-")) refresh();
            // A card that didn't go in at start stays in the folder for the next start.
            if (firstStartPending && (command == cardCommand("state", 0) || command == cardCommand("put-in", 0))) {
                firstStartPending = false;
                if (!stopping) {
                    if (command == cardCommand("put-in", 0)) failure(tr("Couldn't put the card in. %1").arg(frondDanaCards::message(message)));
                    if (secondSlot()) {
                        secondStartPending = true;
                        send("sd2-state");
                    } else send("network-state");
                    return;
                }
            }
            if (secondStartPending && (command == "sd2-state" || command == cardCommand("put-in", 1))) {
                secondStartPending = false;
                if (!stopping) {
                    if (command == cardCommand("put-in", 1)) failure(tr("Couldn't put card 2 in. %1").arg(frondDanaCards::message(message)));
                    send("network-state");
                    return;
                }
            }
            if (command == "ms-type") msExportPending = false;
            if (command == "ms-protection" || command == "ms-read-only" ||
                command == "sd-protection" || command == "sd-read-only") { protectionKnown = false; refresh(); }
            if (command == "sd2-protection" || command == "sd2-read-only") { protection2Known = false; refresh(); }
            if (!stopping && command == "sd-protection" && protectionStartPending) {
                protectionStartPending = false;
                secondStartPending = secondSlot();
                send(secondStartPending ? "sd2-state" : "network-state");
                return;
            }
            if (command == "headphones") refresh();
            if (command == "sd2-protection" && protection2StartPending) {
                protection2StartPending = false;
                if (!stopping) { send("network-state"); return; }
            }
            if (command == "microphone-mode") { microphoneArmed = false; microphoneState->setText(message); }
            if (command == "camera-mode") { showCamera(message.startsWith("pattern") ? message : "pattern " + message); refresh(); }
            // A failed switch leaves the core off (serial, infrared) or as it was (Bluetooth); the
            // picker and the hub's attach follow it.
            if (command == "serial-mode") { showSerial("off " + message); attachSerial(); }
            if (command == "usb-mode") {
                if (frondFirmware::isZaurus(runningDevice) && !stopping) send("usb-state");
                else showUsb("off " + message);
            }
            if (command == "irda-mode") {
                if (runningPreferences.infrared == "printer") { printerClearHeld(irPrint); irPrint.status = {}; }
                showIrda("off error: " + message); attachInfrared();
            }
            if (command == "bluetooth-mode") {
                bluetoothSent.clear();
                const QSignalBlocker blocked(bluetooth);
                frondLink::addConnectionChoices(bluetooth, bluetoothCoreChoice, false);
                bluetooth->setCurrentIndex(std::max(0, bluetooth->findData(bluetoothCoreChoice.startsWith("socket:") ? QString("socket") : bluetoothCoreChoice)));
                if (bluetoothCoreChoice.startsWith("socket:")) bluetoothSocket->setText(bluetoothCoreChoice.mid(7));
                attachBluetooth();
            }
            if (command == "display" && contrastPending) { const QSignalBlocker blocked(contrast); contrast->setValue(runningPreferences.contrast); }
            if (command == "display") { contrastPending = false; liveDisplay({}); }
            if (stopping) {
                if (command == "save" && savingPath == sessionPath) askStop(message);
                else save();
                return;
            }
            if (code == "not-ready" && (command == "export" || command == "export-db" || command == "install" || command == "launch-app"))
                failure(message + tr("\n\nWait for Palm OS to finish its current activity, then try again."));
            else failure(message);
            if (command == "network-mode" && moduleStartPending) { moduleStartPending = false; send("network-state"); return; }
            if (command == "hold" && !stopping) send("hold-state");
            if (command == "ms-read-only" && !stopping) send("ms-protection");
            return;
        }
        if (command == "ms-type" && msExportPending) {
            msExportPending = false;
            const bool pro = message.startsWith("pro ");
            const auto file = outputFile(tr("Export image"), pro ? tr("Memory Stick Pro images (*.img)") : tr("Memory Stick images (*.frondms)"),
                                         pro ? "Memory Stick Pro.img" : "Memory Stick.frondms");
            if (!file.isEmpty()) send("ms-export", file);
            return;
        }
        if (command == "device-state") {
            showDevice(message);
            cameraRead = frondFirmware::profile(runningDevice).frontend.camera;
            if (stopping) save();
            else if (embedWanted && !embedTried) { embedTried = true; send("window-id"); }
            else afterDevice();
            return;
        }
        if (command == "hold-state") {
            holdKnown = message == "on" || message == "off";
            holdOn = message == "on";
            refresh();
            if (stopping) save();
            else send(storageSupported() ? cardCommand("state", 0) : "network-state");
            return;
        }
        if (command == "hard-reset" && frondFirmware::installsToCard(currentDevice()))
            appsPanel->setDatabases({});
        if ((command == "save" || command == "reset" || command == "hard-reset") && !stopping &&
            frondFirmware::profile(runningDevice).frontend.camera) cameraRead = true;
        if ((command == "hold" || command == "reset" || command == "hard-reset") &&
            !stopping && frondFirmware::profile(runningDevice).frontend.holdPresent) {
            send("hold-state");
            return;
        }
        if (!stopping && frondFirmware::isZodiac(runningDevice) &&
            (command == "cradle" || command == "reset" || command == "hard-reset") && send("cradle-setting")) return;
        if (!stopping && frondFirmware::isZaurus(runningDevice) &&
            (command == "reset" || command == "hard-reset")) {
            zaurusUsbDriveKnown = false;
            send("zaurus-cf-network");
        }
        // frond-68k's state replies go on with the card's key and flags: the first word says it.
        const auto word = message.section(' ', 0, 0);
        if (command == "sd-state" || command == "ms-state") {
            palmWifiInserted = command == "sd-state" && message.section(' ', 1, 1) == "wifi";
            sdKnown = word == "none" || word == "inserted" || word == "ejected";
            cardPresent = palmWifiInserted ? message.section(' ', 2, 2) == "ejected"
                                           : sdKnown && word != "none";
            cardInserted = word == "inserted" && !palmWifiInserted;
        }
        else if (command == "sd-wifi-insert" || command == "sd-wifi-eject" ||
                 (palmWifiInserted && command == "sd-eject")) {
            palmWifiInserted = command == "sd-wifi-insert";
            if (send("sd-state")) return;
        }
        else if (command == "sd-create" || command == "sd-insert" || command == "sd-reinsert" || command == "sd-attach" ||
                 command == "ms-create" || command == "ms-insert" || command == "ms-reinsert" || command == "ms-attach") {
            // frond-68k says ejected for a card attached as a save left it.
            cardPresent = true;
            cardInserted = word != "ejected";
        }
        else if (command == "sd-eject" || command == "ms-eject") cardInserted = false;
        else if (command == "sd-take-out" || command == "ms-take-out") cardPresent = cardInserted = false;
        else if (command == "sd-put-in" || command == "ms-put-in") {
            cardPresent = true;
            cardInserted = code != "ejected";
        }
        if ((command.startsWith("sd-") || command.startsWith("ms-")) &&
            command != "sd-state" && command != "ms-state") sdKnown = true;
        if (command == "sd2-state") {
            sd2Known = word == "none" || word == "inserted" || word == "ejected";
            card2Present = sd2Known && word != "none";
            card2Inserted = word == "inserted";
        }
        else if (command == "sd2-create" || command == "sd2-insert" || command == "sd2-reinsert" || command == "sd2-put-in" ||
                 command == "sd2-attach") {
            card2Present = true;
            card2Inserted = word != "ejected";
        }
        else if (command == "sd2-eject") card2Inserted = false;
        else if (command == "sd2-take-out") card2Present = card2Inserted = false;
        if (command.startsWith("sd2-") && command != "sd2-state") sd2Known = true;
        if (command == "ms-protection" || command == "ms-read-only" || command == "sd-protection" || command == "sd-read-only") {
            protectionKnown = message == "read-only" || message == "writable";
            cardReadOnly->setChecked(message == "read-only");
        }
        if (command == "sd2-protection" || command == "sd2-read-only") {
            protection2Known = message == "read-only" || message == "writable";
            card2ReadOnly->setChecked(message == "read-only");
        }
        if (command == "cf-state") {
            zaurusCfKnown = word == "none" || word == "inserted" || word == "ejected";
            zaurusCfPresent = zaurusCfKnown && word != "none";
            zaurusCfInserted = word == "inserted";
        } else if (command == "cf-insert" || command == "cf-reinsert" || command == "cf-put-in") {
            zaurusCfKnown = zaurusCfPresent = true;
            zaurusCfInserted = code != "ejected" && word != "ejected";
        } else if (command == "cf-eject") {
            zaurusCfInserted = false;
        } else if (command == "cf-take-out") {
            zaurusCfPresent = zaurusCfInserted = false;
        }
        if (command == "cf-protection" || command == "cf-protect") {
            zaurusCfProtectKnown = message == "read-only" || message == "writable";
            zaurusCfProtect->setChecked(message == "read-only");
        }
        if (cardMove.stage != CardMove::None && continueCardMove(command, message)) return;
        if (exchangeStage != ExchangeStage::None) { exchangeResult(true, message); return; }
        if (command.startsWith("cf-")) refresh();
        if (command == "cf-state" && !stopping && zaurusCfNetwork == "off") {
            const auto dir = runningMachineDir();
            const auto slot = frondSessions::zaurusCfSwapOf(dir);
            if (slot && zaurusCfPresent && !zaurusCfInserted && slot->inserted && send("cf-reinsert")) return;
            if (slot && !zaurusCfPresent && QFileInfo::exists(dir + '/' + frondSessions::zaurusExternalCf) &&
                send("cf-put-in", putInArgument(compactFlashSlot, QString::fromLatin1(slot->identity),
                                               slot->writeProtected, slot->inserted))) return;
        }
        if (!stopping && zaurusCfPresent && (command == "cf-state" || command == "cf-insert" || command == "cf-put-in" || command == "cf-eject" ||
                                                     command == "cf-reinsert") &&
            send("cf-protection")) return;
        if (!stopping && zaurusSdFamilyState.isEmpty() &&
            (command == "cf-state" || command == "cf-protection") && send("zaurus-sd-family")) return;
        if (command == "network-state" || command == "network-mode") {
            const auto index = network->findData(message);
            if (index >= 0) network->setCurrentIndex(index);
        }
        if (command == "microphone-state" || command == "microphone-mode") {
            microphoneArmed = message == "on";
            microphoneState->setText(message.startsWith("off ") ? message.mid(4) : QString());
            if (command == "microphone-mode") {
                runningPreferences.microphone = microphoneArmed;
                frondSessions::writePreferences(sessionPath, runningPreferences);
            }
        }
        if (command == "camera-state" || command == "camera-mode") { showCamera(message); refresh(); if (command == "camera-state") return; }
        if (command=="keyboard-state" || command=="keyboard-attach") keyboard->setChecked(message=="attached");
        // Without Palm's driver the keys go nowhere, so say so once the keyboard is in.
        if (command == "keyboard-attach" && ok && message == "attached" && !stopping) {
            keyboardDriverCheck = true;
            if (send("db-list")) return;
            keyboardDriverCheck = false;
        }
        if (command == "gamepad") gamepadReply(message);
        if (command == "headphones" || command == "zaurus-remote") {
            if (command == "zaurus-remote") zaurusRemoteState = message;
            else if (zaurusRemoteState == "in") zaurusRemoteState = "out";
            runningPreferences.headphonesIn = command == "headphones" && message == "in";
            if (const auto error = frondSessions::writePreferences(sessionPath, runningPreferences); !error.isEmpty()) failure(error);
            refresh();
        }
        if (command == "display" && contrastPending) {
            contrastPending = false;
            runningPreferences.contrast = contrast->value();
            runningPreferences.contrastSet = true;
            if (const auto error = frondSessions::writePreferences(sessionPath, runningPreferences); !error.isEmpty()) failure(error);
        }
        if (command == "serial-mode") { runningPreferences.serial = serialChoice(); savePeripherals(); attachSerial(); }
        if (command == "serial-state" || command == "serial-mode") showSerial(message);
        if (command == "usb-mode" && !frondFirmware::isZaurus(runningDevice)) {
            runningPreferences.usb = usbArgument();
            savePeripherals();
        }
        if (command == "usb-state" || command == "usb-mode") showUsb(message);
        if (command == "irda-mode") {
            if (runningPreferences.infrared == "printer" && irdaChoice() != "printer") { printerClearHeld(irPrint); irPrint.status = {}; }
            runningPreferences.infrared = irdaChoice(); savePeripherals(); attachInfrared();
        }
        if(command=="irda-state" || command=="irda-mode")showIrda(message);
        if(command=="bluetooth-state" || command=="bluetooth-mode") {
            if(command=="bluetooth-mode") {
                bluetoothCore = bluetoothSent.isEmpty() ? bluetoothArgument() : bluetoothSent;
                bluetoothSent.clear();
                bluetoothCoreChoice = runningPreferences.bluetooth = bluetoothChoice();
                savePeripherals();
                attachBluetooth();
            }
            showBluetooth(message);
        }
        refresh();
        // A mode picked while the core was answering the one before is sent now, unless the core already has it.
        if (command == "bluetooth-mode" && !stopping && client.running()) {
            if (bluetoothViaHub()) applyBluetoothLink();
            else if (const auto argument = bluetoothArgument(); argument != bluetoothCore && client.available() && send("bluetooth-mode", argument)) bluetoothSent = argument;
        }
        if (command == "network-state" && !stopping && !frondFirmware::isDana(runningDevice)) { send("keyboard-state"); return; }
        if (command == "keyboard-state" && !stopping && frondFirmware::capabilities(runningDevice).serial && serialArgument() != "off") { send("serial-state"); return; }
        if ((command == "keyboard-state" || command == "serial-state") && !stopping &&
            (frondFirmware::isZaurus(runningDevice) ||
             (frondFirmware::capabilities(runningDevice).usb && usbArgument() != "off"))) { send("usb-state"); return; }
        const bool m68k = frondFirmware::runs68k(runningDevice);
        // frond-68k: slot 1's card goes in by path now when the core left it out at start.
        bool firstDone = false;
        if (firstStartPending && !stopping && (command == cardCommand("state", 0) || command == cardCommand("put-in", 0))) {
            if (command == cardCommand("state", 0)) {
                const auto argument = cardPresent ? QString() : frondCards::startAttachArgument(sessionFolder(), runningMachineDir(), 0);
                if (!argument.isEmpty() && send(cardCommand("put-in", 0), argument)) return;
            }
            firstStartPending = false;
            firstDone = true;
        }
        const bool zodiac = frondFirmware::isZodiac(runningDevice);
        const bool sdWriteProtection = deviceProfileSdWriteProtection5(int(runningDevice));
        if (!stopping && sdWriteProtection && cardPresent && command == "sd-state" && send("sd-protection")) {
            protectionStartPending = true;
            return;
        }
        const bool protectedStart = command == "sd-protection" && protectionStartPending;
        if (command == "sd-protection") protectionStartPending = false;
        if ((command == "sd-state" || protectedStart || firstDone) && !stopping && secondSlot()) {
            secondStartPending = true;
            send("sd2-state");
            return;
        }
        // A changed card that the core left out of slot 2 goes in after startup.
        if (secondStartPending && command == "sd2-state" && !stopping && !card2Present) {
            const auto argument = m68k ? frondCards::startAttachArgument(sessionFolder(), runningMachineDir(), 1)
                                       : frondCards::secondPutIn(sessionFolder(), runningMachineDir());
            if (!argument.isEmpty() && send(cardCommand("put-in", 1), argument)) return;
        }
        if (secondStartPending && !stopping && (command == "sd2-state" || command == cardCommand("put-in", 1))) {
            secondStartPending = false;
            protection2StartPending = zodiac && card2Present && send("sd2-protection");
            if (!protection2StartPending) send("network-state");
            return;
        }
        if (!stopping && sdWriteProtection && cardPresent &&
            (command == "sd-create" || command == "sd-insert" || command == "sd-put-in")) {
            send("sd-protection");
            return;
        }
        if (!stopping && zodiac) {
            if (card2Present && (command == "sd2-create" || command == "sd2-insert" || command == "sd2-put-in" ||
                                 command == "sd2-state"))
                { send("sd2-protection"); return; }
            // Only the start chain goes on to the network; a query after a card change ends there.
            if (command == "sd2-protection" && protection2StartPending) {
                protection2StartPending = false;
                send("network-state");
                return;
            }
        }
        if ((command == "sd-state" || command == "ms-state" || protectedStart || firstDone) && !stopping) {
            if (frondFirmware::isZaurus(runningDevice) && !zaurusCfKnown &&
                send(zaurusCfNetwork.isEmpty() ? "zaurus-cf-network" : "cf-state")) return;
            send(command == "ms-state" && cardPresent && !m68k ? "ms-protection" : "network-state"); return;
        }
        if (command == "ms-protection" && !stopping) { send("network-state"); return; }
        // The Dana's USB port always gets the machine's choice, Off included, since a session brings the
        // device it was saved with.
        if ((command == "network-state" || (command == "network-mode" && moduleStartPending)) && !stopping) {
            const auto caps = frondFirmware::capabilities(runningDevice);
            // The Dana Wireless's radio first, as the machine had it.
            if (caps.builtInWifi && !moduleStartSent) {
                moduleStartSent = moduleStartPending = true;
                if (send("network-mode", runningPreferences.wifiModule ? "wireless" : "disabled")) return;
                moduleStartPending = false;
            }
            moduleStartPending = false;
            const auto& port = runningPreferences.usbPort;
            if (caps.usbPrinter && port == "printer") {
                usbPrint.stage = PrinterStage::Chain;
                if (send("printer", "attach on")) return;
                usbPrint.stage = PrinterStage::None;
            } else if (caps.usbPrinter || caps.usbWifi) {
                usbPortStart = true;
                if (send("usb-port", caps.usbWifi && port == "wifi" ? "wifi" : "off")) return;
                usbPortStart = false;
            }
        }
        if ((command == "ms-create" || command == "ms-insert" || command == "ms-reinsert" || command == "ms-put-in") && !stopping) { send("ms-protection"); return; }
        // A new machine's cards go in one slot after another once its start replies are in.
        if (!startCards.isEmpty() && command != "save" && putInStartCard()) return;
        notify(command == "save" ? tr("Saved.") : tr("Running. Sessions save automatically on close."));
        const bool savedWorkingCopy = command == "save" && savingPath == sessionPath;
        if (command == "save") {
            if (savedWorkingCopy) {
                // While Files has the card out, the slot keeps swap until it's back in.
                if (exchangeStage == ExchangeStage::None) {
                    const auto dir = frondSessions::machineDirOf(sessionPath);
                    frondCards::clearSwap(dir);
                    if (zaurusCfPresent) QFile::remove(dir + '/' + frondSessions::zaurusExternalCfSlot);
                }
                if (stopping) finalSaved = true;
                settings.setValue("lastSession", sessionPath); settings.sync();
                QFile::remove(frondSessions::markerPath(sessionPath));
                QFile::remove(frondSessions::workPath(sessionPath));
                refreshSessions();
            }
            if (!savedWorkingCopy) {
                auto error = frondSessions::writePreferences(savingPath, runningPreferences);
                // Save a Copy wrote into a staging folder; it replaces the destination only now. It
                // carries slot.json as an export does.
                if (error.isEmpty() && !pendingCopy.isEmpty())
                    error = frondCards::stageSlot(runningMachineDir(), frondSessions::machineDirOf(savingPath));
                if (error.isEmpty() && !pendingCopy.isEmpty()) error = frondSessions::publishStaged(copyStaging, pendingCopy);
                if (!pendingCopy.isEmpty()) frondSessions::removeStaging(copyStaging);
                pendingCopy.clear(); copyStaging.clear();
                if (!error.isEmpty()) failure(error);
            }
            copyLock.reset();
            savingPath.clear();
        }
        if (command == "save" && hardResetAfterSave && !stopping) {
            hardResetAfterSave = false;
            if (savedWorkingCopy) { send("hard-reset"); return; }
        }
        if (stopping && command != "quit") {
            if (savedWorkingCopy) send("quit");
            else save();
        }
        // The camera goes back to the pattern on a save, reset or load; read it once the other replies are in.
        else if (cameraRead && !stopping && command != "camera-state") { cameraRead = false; send("camera-state"); }
    });
    networkTip = network->toolTip(); keyboardTip = keyboard->toolTip(); serialTip = serial->toolTip();
    usbTip = usb->toolTip(); irdaTip=irda->toolTip();
    frondCards::startUp(sessionFolder(), QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/dana-cards"));
    refreshSessions();
    notify(tr("Ready. Sessions are saved automatically when you close Frond."));
    QTimer::singleShot(0, this, [this] {
        if (startupHandled) return;
        startupHandled = true;
        const auto last = settings.value("lastSession").toString();
        if (settings.value("resume", true).toBool() && QFileInfo::exists(last)) openSession(last, true);
    });
}
// The bar's name and subtitle. With the readout on and the Palm not embedded, the speed goes in the subtitle.
// The network modes the device supports: all of them, or off and Virtual Wi-Fi only.
void MainWindow::fillNetworkModes(bool wifiOnly) {
    const auto current = network->currentData().toString();
    networkWifiOnly = wifiOnly;
    network->clear();
    network->addItem(tr("Disabled"), "disabled");
    network->addItem(tr("Virtual Wi-Fi (Frond)"), "wireless");
    if (!wifiOnly) {
        network->addItem(tr("Internet via host"), "internet");
        network->addItem(tr("Simulated echo server"), "connected");
        network->addItem(tr("Simulated connection timeout"), "timeout");
        network->addItem(tr("Simulated disconnection"), "disconnected");
    }
    if (const int at = network->findData(current); at >= 0) network->setCurrentIndex(at);
}

void MainWindow::updateBarMachine() {
    const auto speed = runningPreferences.showMips && !embedded ? speedText : QString();
    const auto machine = client.running() && !sessionPath.isEmpty() ? QFileInfo(sessionPath).completeBaseName() : QString();
    runningBar->setMachine(machine, runningRules::subtitle(runningRules::traitsFor(currentDevice()), runningPreferences.fastEngine,
                                                           frondFirmware::deviceName(currentDevice()), speed, machine));
}
void MainWindow::refresh() {
    const bool running = client.running();
    danaControls->setVisible(running && frondFirmware::isDana(runningDevice));
    danaControls->setEnabled(running && !stopping);
    home->setVisible(!running);
    runArea->setVisible(running);
    palmHolder->setVisible(running && embedded);
    barHandle->setVisible(running && !runningBar->barShown() && !fullScreenOn);
    statusBar()->setVisible(!running);
    if (running != machineMenuShown) {
        machineMenuShown = running;
        centralWidget()->layout()->setContentsMargins(running ? QMargins() : QMargins(9, 9, 9, 9));
        if (running) {
            menuBar()->insertMenu(helpMenu->menuAction(), runningBar->menu());
            listGeometry = saveGeometry();
            appsStale = true;
        } else {
            leaveFullScreen();
            menuBar()->removeAction(runningBar->menu()->menuAction());
            runningBar->setBarShown(true);
            panels->open(-1);
            // The panel's and the Palm's minimum sizes go with them once the layout settles.
            panels->setMinimumWidth(0); panels->setMaximumWidth(QWIDGETSIZE_MAX);
            if (layout()) layout()->activate();
            centralWidget()->layout()->activate();
            if (!listGeometry.isEmpty()) {
                restoreGeometry(listGeometry);
                QTimer::singleShot(0, this, [this, geometry = listGeometry] { if (!client.running()) restoreGeometry(geometry); });
            }
            listGeometry.clear();
        }
        if (running) fitWindow();
    }
    for (auto* state : {serialState, usbState, irdaState, bluetoothState, microphoneState, cameraState}) state->setVisible(!state->text().isEmpty());
    setWindowTitle(running && !sessionPath.isEmpty() ? QFileInfo(sessionPath).completeBaseName() : tr("Frond"));
    const auto* current = sessionList->currentItem();
    startButton->setEnabled(!running && !busy && current && !current->data(Qt::UserRole + 1).toBool());
    addButton->setEnabled(!running && !busy);
    stopButton->setEnabled(running && !busy && !stopping);
    const auto caps = frondFirmware::capabilities(currentDevice());
    const bool palmWifiAvailable = deviceProfileHasPalmSdioWifi5(int(currentDevice()));
    const bool supportsNetwork = caps.network || palmWifiAvailable;
    const bool wifiOnly = caps.wifiOnlyNetwork || (palmWifiAvailable && !caps.network);
    if (wifiOnly != networkWifiOnly) fillNetworkModes(wifiOnly);
    const bool infraredKeyboard = frondFirmware::infraredKeyboard(currentDevice());
    const bool linkedCards = frondFirmware::linkedCards(currentDevice());
    // A connector the device has that isn't emulated yet, greyed out.
    const QString pendingUsb = QString::fromLatin1(deviceProfilePendingUsb5(int(currentDevice())));
    auto* pending = findChild<QLabel*>("danaPendingPeripherals");
    pending->setText(tr("%1: not available yet").arg(pendingUsb));
    pending->setVisible(!pendingUsb.isEmpty());
    printerPanel->setSupported(caps.usbPrinter, caps.usbWifi);
    printerPanel->setModuleSupported(caps.builtInWifi);
    printerPanel->setEnabled(running && !stopping);
    irPrint.panel->setEnabled(running && !stopping);
    const bool linkedStick = linkedCards && deviceProfileLinkedStick5(frondFirmware::profile(currentDevice()));
    portableExport->setVisible(linkedCards && !linkedStick && running);
    portableExport->setEnabled(client.available() && !busy && !stopping && exchangeStage == ExchangeStage::None);
    const auto reason = tr("Not available on the %1 yet").arg(frondFirmware::deviceName(currentDevice()));
    auto note = [&](QWidget* w, bool supported, const QString& tip) { w->setToolTip(supported ? tip : reason); };
    note(network, supportsNetwork, networkTip); note(keyboard, infraredKeyboard, keyboardTip);
    note(serial, caps.serial, serialTip); note(serialPort, caps.serial, {});
    const bool zaurus = frondFirmware::isZaurus(currentDevice());
    note(usb, caps.usb || zaurus, frondFirmware::usbNetwork(currentDevice()) ? QString() : usbTip); note(usbPort, caps.usb, {});
    note(irda, caps.infrared, infraredKeyboard ? irdaTip + " " + tr("Detach the infrared keyboard first.") : irdaTip);note(irdaPort,caps.infrared,{});
    const bool enabled = client.available() && !busy && !stopping && exchangeStage == ExchangeStage::None;
    for (auto* w : runningButtons) w->setEnabled(enabled);
    saveCopyButton->setEnabled(enabled && !frondFirmware::isZaurus(currentDevice()));
    microphoneToggle->setEnabled(enabled && caps.microphone);
    microphoneToggle->setChecked(running && microphoneArmed);
    cameraBox->setEnabled(enabled && frondFirmware::profile(currentDevice()).frontend.camera);
    soundToggle->setEnabled(enabled && caps.sound);
    soundToggle->setChecked(caps.sound && runningPreferences.audio);
    const bool headphonesSupported = zaurus || deviceProfileHasPalmBoardInputs5(int(currentDevice()));
    const bool remoteAttached = zaurus && zaurusRemoteState == "in";
    const bool remoteKnown = zaurusRemoteState == "in" || zaurusRemoteState == "out";
    const bool jackReady = enabled && zaurusRemoteKey.isEmpty();
    headphonesToggle->setVisible(headphonesSupported);
    headphonesToggle->setEnabled(jackReady && headphonesSupported);
    headphonesToggle->setChecked(running && runningPreferences.headphonesIn && !remoteAttached);
    zaurusRemoteToggle->setVisible(zaurus);
    zaurusRemoteToggle->setEnabled(jackReady && remoteKnown);
    zaurusRemoteToggle->setChecked(remoteAttached);
    zaurusRemoteKeys->setVisible(remoteAttached);
    zaurusRemoteKeys->setEnabled(jackReady);
    showBattery();
    note(soundToggle, caps.sound, {});
    // A 68k device's missing hardware isn't shown at all; on the others it's greyed.
    const bool m68k = frondFirmware::runs68k(currentDevice());
    const bool listsPresentOnly = runningRules::traitsFor(currentDevice()).listsPresentOnly;
    auto shown = [&](bool present, std::initializer_list<QWidget*> widgets) {
        for (auto* w : widgets) w->setVisible(present);
    };
    {
        const QSignalBlocker blocked(irda);
        const auto mode = irda->currentData();
        frondLink::setPhoneChoice(irda, caps.irPhone);
        if (const int at = irda->findData(mode); at >= 0) irda->setCurrentIndex(at);
    }
    {
        const QSignalBlocker blocked(serial);
        const auto mode = serial->currentData();
        frondLink::setModemChoice(serial, caps.modem);
        frondLink::setPppChoice(serial, m68k && caps.serial && frondFirmware::directPpp(currentDevice()));
        frondLink::setKeyboardChoice(serial, m68k && caps.serial, frondFirmware::serialKeyboard(currentDevice()));
        if (const int at = serial->findData(mode); at >= 0) serial->setCurrentIndex(at);
    }
    shown(!frondFirmware::serialAbsent(currentDevice()), {serialLabel, serial, serialPort});
    if (frondFirmware::serialAbsent(currentDevice())) serialState->setVisible(false);
    shown(!listsPresentOnly || supportsNetwork, {networkLabel, network});
    shown(!listsPresentOnly || infraredKeyboard, {keyboardLabel, keyboard});
    shown(!listsPresentOnly || caps.usb, {usbLabel, usb, usbPort});
    shown(!listsPresentOnly || caps.bluetooth, {bluetoothLabel, bluetooth, bluetoothSocket});
    shown(!listsPresentOnly || caps.microphone, {microphoneLabel, microphoneToggle});
    shown(frondFirmware::profile(currentDevice()).frontend.camera, {cameraLabel, cameraBox});
    if (!frondFirmware::profile(currentDevice()).frontend.camera) cameraState->setVisible(false);
    if (listsPresentOnly) for (auto* state : {usbState, bluetoothState}) state->setVisible(false);
    shown(frondFirmware::lcdContrast(currentDevice()), {contrastLabel, contrast});
    shown(!m68k, {mipsToggle});
    shown(embedded, {sizeLabel, sizeSlider});
    shown(runningRules::traitsFor(currentDevice()).keyboardChoice, {keyboardShow});
    shown(currentDevice() == frondFirmware::deviceFromId("psion-revo-plus"), {psionModelLabel, psionModelBox});
    shown(caps.vibrate, {rumbleToggle});
    rumbleToggle->setText(frondFirmware::profile(currentDevice()).board == DeviceBoard5::imx1Zodiac ? tr("Rumble") : tr("Vibrate"));
    shown(!listsPresentOnly || frondAudio::lowLatencyAvailable(currentDevice()), {fastAudioToggle});
    fastAudioToggle->setEnabled(enabled && frondAudio::lowLatencyAvailable(currentDevice()));
    const auto& jogFrontend = frondFirmware::profile(currentDevice()).frontend;
    shown(frondSessions::jogControlsShown(jogFrontend), {jogLabel, jogBox});
    shown(frondSessions::jogLandscapeShown(jogFrontend), {jogLandscapeLabel, jogLandscapeBox});
    jogBox->setItemText(jogBox->findData(int(frondSessions::JogControls::keyboard)),
        frondSessions::jogControlsLabel(frondSessions::JogControls::keyboard, frondSessions::jogBesideButtons(jogFrontend)));
    shown(true, {speedLabel, speedBox});
    // Refilled only when the device family changes, so an open list isn't rebuilt by a later refresh.
    if (speedBox->count() != frondSessions::speedChoices(m68k).size())
        fillSpeedBox(speedBox, m68k, frondSessions::speedName(runningPreferences));
    liveDisplay({});
    shown(frondFirmware::isZodiac(currentDevice()), {cradleToggle});
    cradleToggle->setEnabled(enabled && !cradleSetting.isEmpty());
    cradleToggle->setChecked(cradleSetting == "attached");
    shown(frondFirmware::hasHotSyncButton(currentDevice()), {hotSyncButton});
    hotSyncButton->setEnabled(enabled && !(cradleSetting == "detached"));
    shown(!m68k && !frondFirmware::isPsion(currentDevice()), {rotateButton});
    shown(frondFirmware::isZaurus(currentDevice()), {zaurusLidLabel, zaurusLid, zaurusBatteryDoor});
    zaurusLid->setEnabled(enabled && zaurusLid->currentIndex() >= 0);
    zaurusBatteryDoor->setEnabled(enabled && zaurusLid->currentIndex() >= 0);
    contrast->setEnabled(enabled);
    const auto& frontend = frondFirmware::profile(currentDevice()).frontend;
    holdLabel->setVisible(frontend.holdPresent);
    holdToggle->setVisible(frontend.holdPresent);
    holdLabel->setEnabled(frontend.holdSupported);
    holdToggle->setEnabled(enabled && frontend.holdSupported && holdKnown);
    holdToggle->setChecked(holdKnown && holdOn);
    note(holdToggle, frontend.holdSupported, {});
    importAction->setEnabled(!running && !busy);
    network->setEnabled(enabled && supportsNetwork);
    keyboard->setEnabled(enabled && infraredKeyboard && irda->currentData()=="off");
    const bool editable = !busy && !stopping && (!running || enabled);
    const auto protocol = frondDesktopSync::protocol(currentDevice());
    const bool syncAvailable = frondDesktopSync::available(protocol);
    syncSettingsButton->setVisible(syncAvailable);
    syncSettingsButton->setEnabled(enabled && !syncRunning);
    const auto offerMode = [](QComboBox* combo, const char* data, bool on) {
        const int row = combo->findData(data);
        if (auto* model = qobject_cast<QStandardItemModel*>(combo->model()))
            if (auto* item = model->item(row)) item->setEnabled(on);
        if (auto* view = qobject_cast<QListView*>(combo->view())) view->setRowHidden(row, !on);
    };
    const bool hotSyncAvailable = syncAvailable && frondDesktopSync::cradleHotSync(currentDevice());
    const bool usbSyncAvailable = syncAvailable && frondDesktopSync::usbHotSync(currentDevice());
    offerMode(serial, "sync", hotSyncAvailable);
    if (!hotSyncAvailable && serial->currentData() == "sync") serial->setCurrentIndex(serial->findData("off"));
    serial->setEnabled(editable && caps.serial);
    serialPort->setEnabled(caps.serial && serial->currentData() == "tcp"); serialPort->setReadOnly(!editable);
    if (!frondFirmware::serialAbsent(currentDevice())) serialPort->setVisible(!serial->currentData().toString().startsWith("link:"));
    // Windows CE's USB is a network link (RNDIS): on or off, no endpoint.
    const bool usbNetwork = frondFirmware::usbNetwork(currentDevice());
    // Rows the device doesn't take are hidden in the list and disabled, so the wheel and arrow keys skip them too.
    offerMode(usb, "on", usbNetwork && !zaurus);
    offerMode(usb, "pty", !usbNetwork);
    offerMode(usb, "tcp", !usbNetwork);
    offerMode(usb, "sync", usbSyncAvailable);
    offerMode(usb, "storage-probe", zaurus);
    offerMode(usb, "pc-link", zaurus);
    const auto usbMode = usb->currentData().toString();
    offerMode(usb, "probe", zaurus && usbMode == "probe");
    if (usbMode != "off") {
        const bool available = zaurus ? usbMode == "storage-probe" || usbMode == "pc-link" || usbMode == "probe"
            : usbNetwork ? usbMode == "on" : usbMode == "pty" || usbMode == "tcp" || (usbMode == "sync" && usbSyncAvailable);
        if (!available) usb->setCurrentIndex(usb->findData("off"));
    }
    usbLabel->setText(usbNetwork ? tr("USB") : tr("USB HotSync"));
    if (usbNetwork) usbPort->setVisible(false);
    usb->setEnabled(editable && (zaurus ? running && zaurusUsbDriveKnown && !zaurusUsbDriveAttached : caps.usb));
    usbPort->setEnabled(caps.usb && usb->currentData() == "tcp"); usbPort->setReadOnly(!editable);
    // IR HotSync: the HotSync app's IR to a PC/Handheld, on a HotSync device with infrared.
    const bool irSyncAvailable = syncAvailable && protocol == frondDesktopSync::Protocol::hotSync && caps.infrared && irSyncWorks;
    offerMode(irda, "sync", irSyncAvailable);
    if (!irSyncAvailable && irda->currentData() == "sync") irda->setCurrentIndex(irda->findData("off"));
    irda->setEnabled(editable && caps.infrared && !keyboard->isChecked());
    irdaPort->setEnabled(caps.infrared && !keyboard->isChecked() && irda->currentData()=="tcp"); irdaPort->setReadOnly(!editable);
    irdaPort->setVisible(!irda->currentData().toString().startsWith("link:"));
    bluetooth->setEnabled(editable && caps.bluetooth);
    bluetoothSocket->setEnabled(caps.bluetooth && bluetooth->currentData() == "socket"); bluetoothSocket->setReadOnly(!editable);
    if (!listsPresentOnly || caps.bluetooth) bluetoothSocket->setVisible(bluetooth->currentData() == "socket");
    bluetooth->setToolTip(caps.bluetooth ? QString() : reason);
    // Which card buttons show follows the card's state, as on Android.
    const bool memoryStick = this->memoryStick();
    const bool supported = storageSupported();
    const bool second = secondSlot();
    storageHeading->setText(second ? tr("Card 1") : memoryStick ? tr("Memory Stick") : tr("SD card"));
    panels->setTitle(1, tr("Storage"));
    internalButton->setEnabled(enabled && !internalFiles);
    auto traits = runningRules::traitsFor(currentDevice(), powerSupported);
    traits.syncManager = protocol != frondDesktopSync::Protocol::none;
    const bool guest = traits.guestServices;
    const bool sisInstall = frondFirmware::isPsion(currentDevice());
    appsPanel->setEnabled(enabled && (guest || traits.cardInstall || zaurus || sisInstall));
    appsPanel->setInstallOnly(!guest, !guest && traits.cardInstall);
    appsPanel->setPackageQueue(zaurus);
    appsPanel->setToolTip(guest || traits.cardInstall || zaurus || sisInstall ? QString() : reason);
    zaurusSdFamilyRow->setVisible(zaurus && supported);
    zaurusSdFamily->setEnabled(enabled && !cardInserted && !zaurusSdFamilyState.isEmpty());
    const bool psion = frondFirmware::isPsion(currentDevice());
    internalHeading->setText(zaurus ? tr("Internal CF") : psion ? tr("C: drive") : tr("Internal"));
    internalHeading->setVisible(!zaurus || frondFirmware::hasZaurusMicrodrive(currentDevice()));
    internalButton->setVisible(!zaurus);
    psionBackupButton->setVisible(psion);
    psionRestoreButton->setVisible(psion);
    psionBackupButton->setEnabled(enabled && !internalFiles && !internalJob.active);
    psionRestoreButton->setEnabled(enabled && !internalFiles && !internalJob.active);
#ifdef Q_OS_WIN
    zaurusPcLinkButton->setVisible(false);
#else
    zaurusPcLinkButton->setVisible(zaurus);
#endif
    zaurusPcLinkButton->setEnabled(enabled && !zaurusUsbCableAttached && !zaurusUsbDriveAttached);
    zaurusUsbDrivePanel->setVisible(zaurus);
    zaurusUsbDrivePanel->setEnabled(enabled);
    zaurusUsbDriveState->setText(!zaurusUsbDriveKnown ? tr("Not known") :
                                 zaurusUsbDriveAttached ? tr("Read-only") : tr("No drive"));
    zaurusUsbDriveRetry->setVisible(!zaurusUsbDriveKnown);
    zaurusUsbDriveInsert->setVisible(zaurusUsbDriveKnown && !zaurusUsbDriveAttached);
    zaurusUsbDriveInsert->setEnabled(!zaurusUsbCableAttached);
    zaurusUsbDriveEject->setVisible(zaurusUsbDriveKnown && zaurusUsbDriveAttached);
    zaurusCfPanel->setVisible(zaurus);
    zaurusCfPanel->setEnabled(enabled);
    const bool cfNetworkAttached = zaurusCfNetwork == "ethernet" || zaurusCfNetwork == "wifi";
    const bool cfSlotFree = zaurusCfKnown && !zaurusCfInserted && zaurusCfNetwork == "off";
    zaurusEthernet->setVisible(cfSlotFree);
    zaurusWifi->setVisible(cfSlotFree);
    zaurusCfNetworkEject->setVisible(cfNetworkAttached);
    zaurusCfReconnect->setVisible(cfNetworkAttached && zaurusCfNetworkStatus == "offline");
    zaurusCfState->setText(zaurusCfNetwork == "ethernet" ? tr("Billionton BIL-10BT Ethernet") :
                           zaurusCfNetwork == "wifi" ? tr("D-Link DCF-660W Wi-Fi") :
                           !zaurusCfKnown ? tr("Not known") : !zaurusCfPresent ? tr("No card")
                           : zaurusCfInserted ? tr("Inserted") : tr("Ejected"));
    zaurusCfRetry->setVisible(!zaurusCfKnown || zaurusCfNetwork.isEmpty() ||
                             (zaurusCfPresent && !zaurusCfProtectKnown));
    zaurusCfAttach->setText(zaurusCfPresent ? tr("Replace image…") : tr("Import image…"));
    zaurusCfAttach->setVisible(cfSlotFree);
    zaurusCfReinsert->setVisible(zaurusCfPresent && cfSlotFree);
    zaurusCfEject->setVisible(zaurusCfInserted);
    zaurusCfFiles->setVisible(zaurusCfPresent && cfSlotFree);
    zaurusCfExport->setVisible(zaurusCfPresent && cfSlotFree);
    zaurusCfProtect->setVisible(zaurusCfPresent && cfSlotFree);
    zaurusCfProtect->setEnabled(zaurusCfProtectKnown);
    installBenchAction->setEnabled(enabled && guest);
    hardResetButton->setEnabled(runningRules::hardResetEnabled(enabled, traits));
    hardResetButton->setToolTip(traits.hardReset ? QString() : reason);
    storageHeading->setVisible(!listsPresentOnly || linkedCards);
    storageHeading->setEnabled(supported);
    sdStatus->setEnabled(supported);
    const bool known = sdKnown && running && supported;
    palmWifiCard->setVisible(known && (palmWifiAvailable || palmWifiInserted));
    palmWifiCard->setEnabled(enabled && !cardInserted);
    palmWifiCard->setText(palmWifiInserted ? tr("Eject Palm Wi-Fi Card") : tr("Insert Palm Wi-Fi Card"));
    sdStatus->setText(!supported ? tr("Not available yet") : !known ? tr("Not known") : !cardPresent ? tr("No card") : cardInserted ? tr("Inserted") : tr("Ejected"));
    // The picker button already says "No card" or the card's name, and Eject shows it's in.
    sdStatus->setVisible((!listsPresentOnly || linkedCards) && (!known || (cardPresent && !cardInserted)));
    sdReinsert->setVisible(known && cardPresent && !cardInserted);
    sdExchange->setVisible(known && cardPresent && (!zaurus || !cardInserted));
    sdEject->setVisible(known && cardInserted);
    sdExport->setVisible(known && cardPresent && !cardInserted);
    const bool zodiac = frondFirmware::isZodiac(runningDevice);
    const bool sdWriteProtection = deviceProfileSdWriteProtection5(int(runningDevice));
    sdRetry->setVisible(!known || ((memoryStick || sdWriteProtection) && cardPresent && !protectionKnown));
    cardPick->setVisible(known);
    cardPick->setText(known ? runningCardName() : tr("No card"));
    // A linked card held by another machine, or free to go in.
    const auto slot = running ? frondCards::readSlot(runningMachineDir()) : frondCards::Slot{};
    QString linkedText;
    bool linkedFree = false;
    if (known && !cardPresent && !slot.link.isEmpty()) {
        frondCards::Card card;
        const auto library = frondCards::libraryFor(sessionFolder());
        if (frondCards::readCard(frondCards::entryDir(library, slot.link), &card)) {
            linkedFree = QFileInfo(frondCards::entryDir(library, slot.link) + '/' + frondCards::fileOfKind(card.kind)).isFile();
            linkedText = linkedFree ? tr("%1 is free").arg(card.name)
                                    : card.machine.isEmpty() ? tr("%1 is in another machine").arg(card.name) : tr("%1 is in %2").arg(card.name, card.machine);
        }
    }
    if (running && !slot.link.isEmpty() && linkedWatcherId != slot.link) {
        linkedWatcherId = slot.link;
        linkedWatcher = std::make_unique<frondCards::FreeWatcher>(frondCards::libraryFor(sessionFolder()), slot.link, [this](bool) { refresh(); });
    }
    linkedState->setText(linkedText);
    linkedState->setVisible(!linkedText.isEmpty() && supported);
    linkedInsert->setVisible(linkedFree && supported);
    for (auto* b : {cardPick, sdReinsert, sdExchange, sdEject, sdExport, sdRetry, linkedInsert}) {
        if (!supported) b->setVisible(false);
        b->setEnabled(enabled && supported);
    }
    if (zaurus && cardInserted) cardPick->setEnabled(false);
    if (palmWifiInserted) {
        sdStatus->hide();
        linkedState->hide();
        for (auto* b : {cardPick, sdReinsert, sdExchange, sdEject, sdExport, sdRetry, linkedInsert})
            b->hide();
    }
    // A frond-68k card still linked from where an older Frond kept it (it couldn't be moved into
    // Cards) can be ejected, put back and exported, but not changed or opened in Files.
    const auto oldPlace = [&](int n) { return m68k && running && present(n) && frondCards::cardFileIn(runningMachineDir(), n).isEmpty(); };
    if (oldPlace(0)) for (auto* b : {cardPick, sdExchange}) b->setEnabled(false);
    // Slot 2, as slot 1 above.
    const bool known2 = sd2Known && running && second;
    storage2Heading->setVisible(second);
    sd2Status->setText(!known2 ? tr("Not known") : !card2Present ? tr("No card") : card2Inserted ? tr("Inserted") : tr("Ejected"));
    sd2Status->setVisible(second && (!known2 || (card2Present && !card2Inserted)));
    sd2Reinsert->setVisible(second && known2 && card2Present && !card2Inserted);
    sd2Exchange->setVisible(second && known2 && card2Present);
    sd2Eject->setVisible(second && known2 && card2Inserted);
    sd2Export->setVisible(second && known2 && card2Present && !card2Inserted);
    sd2Retry->setVisible(second && (!known2 || (zodiac && card2Present && !protection2Known)));
    card2Pick->setVisible(second && known2);
    card2Pick->setText(known2 ? runningCardName(1) : tr("No card"));
    const auto slot2 = running && second ? frondCards::readSlot(runningMachineDir(), 1) : frondCards::Slot{};
    QString linked2Text;
    bool linked2Free = false;
    if (known2 && !card2Present && !slot2.link.isEmpty()) {
        frondCards::Card card;
        const auto library = frondCards::libraryFor(sessionFolder());
        if (frondCards::readCard(frondCards::entryDir(library, slot2.link), &card)) {
            linked2Free = QFileInfo(frondCards::entryDir(library, slot2.link) + '/' + frondCards::fileOfKind(card.kind)).isFile();
            linked2Text = linked2Free ? tr("%1 is free").arg(card.name)
                                      : card.machine.isEmpty() ? tr("%1 is in another machine").arg(card.name) : tr("%1 is in %2").arg(card.name, card.machine);
        }
    }
    if (running && !slot2.link.isEmpty() && linked2WatcherId != slot2.link) {
        linked2WatcherId = slot2.link;
        linked2Watcher = std::make_unique<frondCards::FreeWatcher>(frondCards::libraryFor(sessionFolder()), slot2.link, [this](bool) { refresh(); });
    }
    linked2State->setText(linked2Text);
    linked2State->setVisible(second && !linked2Text.isEmpty());
    linked2Insert->setVisible(second && linked2Free);
    for (auto* b : {card2Pick, sd2Reinsert, sd2Exchange, sd2Eject, sd2Export, sd2Retry, linked2Insert}) b->setEnabled(enabled && second);
    if (oldPlace(1)) for (auto* b : {card2Pick, sd2Exchange}) b->setEnabled(false);
    // frond-68k's stick takes its protection from Cards when it goes in.
    cardReadOnly->setVisible((memoryStick || sdWriteProtection) && supported && known && cardPresent && !m68k);
    cardReadOnly->setEnabled(enabled && protectionKnown && !cardInserted);
    card2ReadOnly->setVisible(zodiac && known2 && card2Present);
    card2ReadOnly->setEnabled(enabled && protection2Known && !card2Inserted);
    runningRules::State state;
    state.ready = enabled;
    state.running = running;
    if (holdKnown) state.hold = holdOn;
    state.keyboardAttached = keyboard->isChecked();
    if (gamepadState == "attached" || gamepadState == "detached") state.gamepad = gamepadState == "attached";
    if (gamepadState == "busy") state.gamepad = false;
    state.gamepadBusy = gamepadState == "busy";
    state.beamOff = irda->currentData() == "off";
    state.microphone = microphoneArmed ? "on" : microphoneState->text().isEmpty() ? "off" : "off " + microphoneState->text();
    state.network = network->currentData().toString();
    state.barShown = runningBar->barShown();
    state.embedded = embedded;
    state.fullScreen = fullScreenOn;
    QList<QPair<QString, QString>> modes;
    for (int i = 0; i < network->count(); i++) modes << qMakePair(network->itemData(i).toString(), network->itemText(i));
    updateBarMachine();
    // The bar's card icon follows slot 1, or slot 2 when slot 1 is empty.
    const bool primaryPresent = cardPresent || palmWifiInserted;
    const bool iconSecond = second && known2 && card2Present && !(known && primaryPresent);
    runningBar->apply(traits, state, iconSecond ? runningRules::cardIcon(true, true, true, card2Inserted)
                                                : runningRules::cardIcon(supported, known, primaryPresent,
                                                                         cardInserted || palmWifiInserted),
                      caps.sound && runningPreferences.audio, modes);
    const bool syncButton = frondDesktopSync::startsFromBar(currentDevice());
    const auto syncLabel = !syncButton ? QString() : protocol == frondDesktopSync::Protocol::hotSync ? tr("HotSync") :
                           protocol == frondDesktopSync::Protocol::activeSync ? tr("ActiveSync") :
                           protocol == frondDesktopSync::Protocol::psion ? tr("Sync") : QString();
    runningBar->setSyncButton(syncLabel, protocol == frondDesktopSync::Protocol::activeSync ? "activesync" : "hotsync",
                              syncAvailable && !syncRunning && enabled && !outOfCradle());
    if (fullScreenOn) showOverlayBar(overlayBarShown);
    else runningBar->setVisible(running && runningBar->barShown());
}
void MainWindow::notify(const QString& text, int ms) {
    if (client.running()) runningBar->say(text, ms);
    else statusBar()->showMessage(text);
}
void MainWindow::togglePanel(int page) { panels->open(panels->current() == page ? -1 : page); }
void MainWindow::panelChanged(int page) {
    runningBar->setOpenPanel(page);
    if (fullScreenOn) {
        placeOverlays();
        if (page < 0 && overlayBarShown) overlayTimer->start();
    }
    if (page != 0 && appsRetryTimer) appsRetryTimer->stop();
    if (page == 0) { appsStale = true; listApps(); }
    setPanelOpen(page >= 0);
}
// Embedded, the panel opens at the right of the Palm and the window grows by its width. Without
// the embedding the window is as wide as a panel needs and as tall as the bar and the open panel.
void MainWindow::setPanelOpen(bool open) {
    const bool changed = open != panelWasOpen;
    panelWasOpen = open;
    if (embedded) {
        panels->setFixedWidth(runningRules::panelWidth);
        // Showing the panel can already stretch the window to the layout's minimum, so opening
        // starts from the width the window had without it.
        if (changed && client.running() && !isMaximized() && !isFullScreen()) {
            // The layout's minimum width drops with the panel; settle it before shrinking.
            runArea->layout()->invalidate();
            centralWidget()->layout()->invalidate();
            if (layout()) { layout()->invalidate(); layout()->activate(); }
            if (open) resize(runningRules::windowWidth(baseWidth, true), height());
            else {
                // The layout's minimum width settles after the panel is gone.
                const int target = std::max(1, width() - runningRules::panelWidth);
                QTimer::singleShot(0, this, [this, target] {
                    if (client.running() && embedded && !panelWasOpen && !isMaximized() && !isFullScreen()) resize(target, height());
                });
            }
        }
        return;
    }
    fitWindow();
}
void MainWindow::fitWindow() {
    if (!client.running() || isMaximized() || isFullScreen() || embedded) return;
    panels->setMinimumHeight(panels->isVisibleTo(this) ? 420 : 0);
    if (layout()) layout()->activate();
    centralWidget()->layout()->activate();
    resize(480, 1);
    // The layout's minimum height settles after the panel is gone.
    QTimer::singleShot(0, this, [this] { if (client.running() && !isMaximized() && !isFullScreen() && !embedded) resize(480, 1); });
}
// Full screen is only for the embedded Palm. The menu bar goes, the bar and an open panel float
// over the Palm (native windows of the main window, so they stack above the embedded one) and the Palm fits the screen.
void MainWindow::toggleFullScreen() {
    if (fullScreenOn) leaveFullScreen();
    else enterFullScreen();
}
void MainWindow::enterFullScreen() {
    if (fullScreenOn || !client.running() || !embedded) return;
    fullScreenOn = true;
    fullScreenWasMaximized = isMaximized();
    fullScreenReturnSize = QSize(panelWasOpen ? baseWidth : width(), height());
    menuBar()->hide();
    removeToolBar(runningBar);
    for (QWidget* w : {static_cast<QWidget*>(runningBar), static_cast<QWidget*>(panels)}) {
        w->setParent(this);
        w->setAttribute(Qt::WA_NativeWindow);
        w->setAutoFillBackground(true);
    }
    bodyLayout->removeWidget(panels);
    barHandle->hide();
    showFullScreen();
    // Full screen takes the desktop's shortcuts, so Ctrl+F1 to F8 and Ctrl+Esc reach the Dana.
    if (frondFirmware::isDana(runningDevice)) send("keyboard-grab", "on");
    overlayBarShown = true;
    panels->setVisible(panels->current() >= 0);
    refresh();
    placeOverlays();
    overlayTimer->start();
}
void MainWindow::leaveFullScreen() {
    if (!fullScreenOn) return;
    // A panel left open would squeeze the Palm in the smaller window.
    panels->open(-1);
    fullScreenOn = false;
    if (frondFirmware::isDana(runningDevice)) send("keyboard-grab", "off");
    overlayTimer->stop();
    edgeTimer->stop();
    panels->setParent(runArea);
    bodyLayout->addWidget(panels);
    panels->setVisible(panels->current() >= 0);
    addToolBar(Qt::TopToolBarArea, runningBar);
    menuBar()->show();
    if (fullScreenWasMaximized) showMaximized();
    else {
        // The window manager brings back the size from before full screen, which is wider by a
        // panel when one was open then.
        showNormal();
        if (fullScreenReturnSize.width() > 0) resize(fullScreenReturnSize);
    }
    refresh();
}
void MainWindow::showOverlayBar(bool on) {
    overlayBarShown = on;
    runningBar->setVisible(on);
    if (on) edgeTimer->stop();
    else if (fullScreenOn) edgeTimer->start();
    placeOverlays();
}
void MainWindow::placeOverlays() {
    if (!fullScreenOn) return;
    // Each is its own X window, so the raise goes to the window; the Palm's goes first.
    const auto raise = [](QWidget* w) { if (w->windowHandle()) w->windowHandle()->raise(); else w->raise(); };
    palmHolder->raisePalm();
    const auto area = runArea->size();
    const auto origin = runArea->mapTo(this, QPoint(0, 0));
    runningBar->setGeometry(origin.x(), origin.y(), area.width(), runningBar->height());
    if (panels->current() >= 0) {
        panels->setGeometry(runningRules::overlayPanel(area, overlayBarShown ? runningBar->height() : 0).translated(origin));
        raise(panels);
    }
    if (overlayBarShown) raise(runningBar);
}
bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (fullScreenOn) {
        if (watched == runningBar && event->type() == QEvent::Enter) overlayTimer->stop();
        else if (watched == runningBar && event->type() == QEvent::Leave) overlayTimer->start();
        else if (watched == runArea && event->type() == QEvent::Resize) QTimer::singleShot(0, this, &MainWindow::placeOverlays);
    }
    return QMainWindow::eventFilter(watched, event);
}
// Shows or hides the bar, keeps the choice in the machine's settings and keeps the Palm's size.
void MainWindow::setBarShown(bool shown) {
    if (shown == runningBar->barShown()) return;
    runningBar->setBarShown(shown);
    barHandle->setVisible(client.running() && !shown);
    runningPreferences.barShown = shown;
    if (!sessionPath.isEmpty() && client.running())
        if (const auto error = frondSessions::writePreferences(sessionPath, runningPreferences); !error.isEmpty()) failure(error);
    if (embedded && !isMaximized() && !isFullScreen()) {
        const int change = runningBar->height() - runningRules::handleHeight;
        resize(width(), height() + (shown ? change : -change));
    }
    refresh();
}
// After the window-id reply and the window-show it may need. The core started fitted for the
// embedding; on its own it goes back to following the Palm's size (Rotate, keyboard, jog).
// frond-68k can't change that live and has no rotation.
void MainWindow::afterEmbedding() {
    if (!embedded && !stopping && !frondFirmware::runs68k(runningDevice) && send("display", "fit=none")) {
        fitOffPending = true;
        return;
    }
    if (stopping) save();
    else afterDevice();
}
// The window-id reply. An X11 or Windows id is wrapped and shown under the bar; anything else leaves the
// core's own window and the bar-only window as they are.
void MainWindow::embedReply(bool ok, const QString& message) {
    const auto id = ok ? runningRules::parseWindowId(message, QGuiApplication::platformName()) : 0;
    embedded = id && palmHolder->embed(id);
    if (!embedded) {
        log->appendPlainText(!ok || !id ? tr("The device stays in its own window: %1").arg(message)
                                        : tr("The device stays in its own window: window %1 couldn't be embedded.").arg(id));
        // A hidden bar couldn't be brought back there; the saved choice stays for the next embedding.
        runningBar->setBarShown(true);
        refresh();
        return;
    }
    panels->setMinimumHeight(0);
    panels->setFixedWidth(runningRules::panelWidth);
    palmHolder->show();
    if (fullScreenOn && frondFirmware::isDana(runningDevice)) send("keyboard-grab", "on");
    if (!isMaximized() && !isFullScreen()) {
        if (layout()) layout()->activate();
        centralWidget()->layout()->activate();
        auto size = sizeHint().expandedTo(minimumSizeHint());
        const auto* screen = windowHandle() ? windowHandle()->screen() : QGuiApplication::primaryScreen();
        if (screen && !screen->availableGeometry().isEmpty()) size = size.boundedTo(screen->availableGeometry().size());
        resize(size);
    }
    refresh();
}
// What follows the device name: the first state questions, in the order the window needs them.
// A display setting changed in the panel: kept in the machine settings, then sent to the core. With
// nothing named it only shows the settings in the controls.
void MainWindow::liveDisplay(const QString& what) {
    if (what.isEmpty() || !client.available()) {
        const QSignalBlocker a(sizeSlider), b(smoothToggle), m(mipsToggle), c(keyboardShow), d(jogBox), e(speedBox), f(jogLandscapeBox);
        if (!sizeSlider->isSliderDown()) sizeSlider->setValue(runningPreferences.scale);
        sizeLabel->setText(tr("Size: %1×").arg(sizeSlider->value() / 4.0));
        smoothToggle->setChecked(runningPreferences.smooth);
        mipsToggle->setChecked(runningPreferences.showMips);
        updateMips();
        keyboardShow->setChecked(runningPreferences.showKeyboard);
        {
            const QSignalBlocker g(psionModelBox), h(rumbleToggle), i(fastAudioToggle);
            psionModelBox->setCurrentIndex(runningPreferences.mako ? 1 : 0);
            rumbleToggle->setChecked(runningPreferences.rumble);
            fastAudioToggle->setChecked(runningPreferences.fastAudio && frondAudio::lowLatencyAvailable(currentDevice()));
        }
        jogBox->setCurrentIndex(std::max(0, jogBox->findData(int(runningPreferences.jogControls))));
        jogLandscapeBox->setCurrentIndex(std::max(0, jogLandscapeBox->findData(int(runningPreferences.jogLandscape))));
        speedBox->setCurrentIndex(std::max(0, speedBox->findData(frondSessions::speedForCore(
            runningPreferences, frondFirmware::runs68k(currentDevice())))));
        return;
    }
    auto prefs = runningPreferences;
    QString command = "display", argument;
    const auto onOff = [](bool on) { return on ? QStringLiteral("on") : QStringLiteral("off"); };
    if (what == "size") prefs.scale = sizeSlider->value();
    else if (what == "smooth") { prefs.smooth = smoothToggle->isChecked(); argument = "smooth=" + onOff(prefs.smooth); }
    else if (what == "mips") {
        prefs.showMips = mipsToggle->isChecked();
        if (const auto error = frondSessions::writePreferences(sessionPath, prefs); !error.isEmpty()) { liveDisplay({}); return failure(error); }
        runningPreferences = prefs;
        updateMips();
        return;
    }
    else if (what == "keyboard") { prefs.showKeyboard = keyboardShow->isChecked(); argument = "keyboard=" + onOff(prefs.showKeyboard); }
    else if (what == "rumble") { prefs.rumble = rumbleToggle->isChecked(); command = "rumble"; argument = onOff(prefs.rumble); }
    else if (what == "jog") {
        prefs.jogControls = frondSessions::JogControls(jogBox->currentData().toInt());
        argument = "jog=" + frondSessions::jogControlsName(prefs.jogControls);
    } else if (what == "jogLandscape") {
        prefs.jogLandscape = frondSessions::JogLandscape(jogLandscapeBox->currentData().toInt());
        argument = "jog-landscape=" + frondSessions::jogLandscapeName(prefs.jogLandscape);
    } else if (what == "speed") {
        frondSessions::setSpeed(&prefs, speedBox->currentData().toString());
        command = "speed"; argument = frondSessions::speedName(prefs);
    }
    if (const auto error = frondSessions::writePreferences(sessionPath, prefs); !error.isEmpty()) { liveDisplay({}); return failure(error); }
    const int oldScale = runningPreferences.scale;
    runningPreferences = prefs;
    if (what == "size") {
        // The core follows the window, so the window is what changes size.
        if (embedded && !isMaximized() && !isFullScreen() && oldScale != prefs.scale) {
            const auto now = palmHolder->size(), next = runningRules::scaledPalm(now, oldScale, prefs.scale);
            resize(width() + next.width() - now.width(), height() + next.height() - now.height());
        }
        sizeLabel->setText(tr("Size: %1×").arg(prefs.scale / 4.0));
        return;
    }
    send(command, argument);
}
// The Battery setting as the core's text. Host mode uses the last host reading; it never reads the host here.
QString MainWindow::batterySpec() const {
    return frondBattery::spec(runningPreferences.batteryMode, runningPreferences.batteryLevel, runningPreferences.batteryCharging,
                              hostBattery, batteryChargingSupported || !batteryKnown);
}
void MainWindow::batteryChanged() {
    auto prefs = runningPreferences;
    prefs.batteryMode = batteryBox->currentData().toString();
    prefs.batteryLevel = batteryLevel->value();
    // A greyed Charging keeps the saved choice; only the text sent drops it.
    if (batteryCharging->isEnabled()) prefs.batteryCharging = batteryCharging->isChecked();
    if (const auto error = frondSessions::writePreferences(sessionPath, prefs); !error.isEmpty()) { showBattery(); return failure(error); }
    runningPreferences = prefs;
    showBattery();
    if (prefs.batteryMode == "host") readHostBattery();
    else applyBattery();
}
// Reads the host's battery on another thread; the reading is sent when it arrives.
void MainWindow::readHostBattery() {
    if (hostWatcher->isRunning()) return;
    hostWatcher->setFuture(QtConcurrent::run([] { return frondBattery::readHost(); }));
}
// Sends the battery text when it differs from the last one sent; tries again shortly if the core is busy.
void MainWindow::applyBattery() {
    if (!client.running() || stopping || !batterySupported) return;
    const auto spec = batterySpec();
    if (spec == batterySent) return;
    if (client.requestBackground("battery", spec)) { batterySent = spec; return; }
    if (batteryRetry) return;
    batteryRetry = true;
    QTimer::singleShot(500, this, [this] { batteryRetry = false; applyBattery(); });
}
void MainWindow::batteryTick() {
    if (!client.running() || stopping) return;
    if (!batteryKnown) client.requestBackground("battery-state");
    else if (runningPreferences.batteryMode == "host") readHostBattery();
}
// Shows the setting in the controls.
void MainWindow::showBattery() {
    const QSignalBlocker a(batteryBox), b(batteryLevel), c(batteryCharging);
    const auto& mode = runningPreferences.batteryMode;
    batteryBox->setCurrentIndex(std::max(0, batteryBox->findData(mode)));
    batteryLevel->setValue(runningPreferences.batteryLevel);
    batteryLevelLabel->setText(tr("Level: %1").arg(runningPreferences.batteryLevel));
    batteryCharging->setChecked(runningPreferences.batteryCharging);
    const bool level = mode == "level";
    batteryLevelLabel->setVisible(level);
    batteryLevel->setVisible(level);
    batteryCharging->setVisible(mode != "host");
    const bool on = client.available() && batteryKnown && batterySupported;
    for (QWidget* w : {static_cast<QWidget*>(batteryBox), static_cast<QWidget*>(batteryLevel)}) w->setEnabled(on);
    batteryCharging->setEnabled(on && batteryChargingSupported);
}
// The speed readout: polled once a second while it is on, for an ARM device that is up and idle.
// The reply starts "312.00 MHz, limit ...".
void MainWindow::updateMips() {
    const bool wanted = runningPreferences.showMips && client.running() && !frondFirmware::runs68k(runningDevice);
    if (!wanted) {
        mipsTimer->stop();
        palmHolder->setMips({});
        if (!speedText.isEmpty()) { speedText.clear(); updateBarMachine(); }
        return;
    }
    if (!mipsTimer->isActive()) { mipsTimer->start(); pollMips(); }
}
void MainWindow::pollMips() {
    // It doesn't use the request slot, so it never holds up or drops anything the user does.
    if (!client.running() || stopping || QApplication::activeModalWidget()) return;
    client.requestBackground("speed-state");
}
// The Camera choices: the test pattern, a picture, and one entry per V4L2 capture device (greyed when there are none).
void MainWindow::fillCamera() {
    const QSignalBlocker blocked(cameraBox);
    const auto current = cameraBox->currentData().toString();
    cameraBox->clear();
    cameraBox->addItem(tr("Test pattern"), "pattern");
    cameraBox->addItem(tr("Picture…"), "picture");
    const auto webcams = frondWebcams::list();
    for (const auto& path : webcams) cameraBox->addItem(webcams.size() == 1 ? tr("Webcam") : tr("Webcam %1").arg(path), "webcam:" + path);
    if (webcams.isEmpty()) {
        cameraBox->addItem(tr("Webcam"), "webcam:");
        if (auto* model = qobject_cast<QStandardItemModel*>(cameraBox->model())) model->item(2)->setEnabled(false);
    }
    const auto index = current.isEmpty() ? -1 : cameraBox->findData(current);
    cameraBox->setCurrentIndex(index >= 0 ? index : 0);
}
// Shows the core's camera state: `pattern`, `picture`, `webcam`, or `pattern REASON` after a failure.
void MainWindow::showCamera(const QString& state) {
    const QSignalBlocker blocked(cameraBox);
    const auto word = state.section(' ', 0, 0);
    cameraState->setText(word == "pattern" ? state.mid(8) : QString());
    if (word == "pattern") cameraBox->setCurrentIndex(0);
    else if (word == "picture") cameraBox->setCurrentIndex(1);
    else if (word == "webcam") {
        const auto index = cameraBox->findData("webcam:" + cameraWebcam);
        cameraBox->setCurrentIndex(index >= 0 ? index : qMin(2, cameraBox->count() - 1));
    }
    cameraState->setVisible(!cameraState->text().isEmpty());
}
void MainWindow::chooseCamera(int index) {
    const auto choice = cameraBox->itemData(index).toString();
    if (choice == "picture") {
        QFileDialog dialog(this, tr("Camera picture"), QDir::homePath(), tr("Pictures (*.png *.jpg *.jpeg *.bmp);;All files (*)"));
        dialog.setObjectName("cameraPicture");
        dialog.setOption(QFileDialog::DontUseNativeDialog);
        dialog.setFileMode(QFileDialog::ExistingFile);
        if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty()) { send("camera-state"); return; }
        send("camera-mode", "picture:" + dialog.selectedFiles().first());
    } else if (choice.startsWith("webcam:")) {
        cameraWebcam = choice.mid(7);
        if (cameraWebcam.isEmpty()) return;
        send("camera-mode", choice);
    } else send("camera-mode", "pattern");
}
void MainWindow::afterDevice() {
    // Asks the core what it supports, once a second until it answers, then the host battery once a minute.
    batteryTimer->start(1000);
    batteryTick();
    const auto protocol = frondDesktopSync::protocol(runningDevice);
    if (frondFirmware::runs68k(runningDevice) && frondFirmware::capabilities(runningDevice).infrared &&
        frondDesktopSync::available(protocol) && protocol == frondDesktopSync::Protocol::hotSync && send("irda-sync-support")) {
        irSyncStartupPending = true;
        return;
    }
    afterIrSync();
}
void MainWindow::afterIrSync() {
    if (frondFirmware::isZodiac(runningDevice) && send("cradle-setting")) {
        cradleStartupPending = true;
        return;
    }
    afterCradle();
}
void MainWindow::afterCradle() {
    send(frondFirmware::profile(runningDevice).frontend.holdPresent ? "hold-state" :
         storageSupported() ? cardCommand("state", 0) : "network-state");
}
// A cradle device out of its cradle has no cable or HotSync button to sync with; network HotSync stays.
bool MainWindow::outOfCradle() const {
    return cradleSetting == "detached" && !deviceProfileNetworkHotSync5(frondFirmware::profile(runningDevice));
}
void MainWindow::showCradle(const QString& state) {
    cradleSetting = state == "attached" || state == "detached" ? state : QString();
    refresh();
}

// The game controller's state, asked in the background each second and when the Machine menu opens,
// so a session load or a peripheral taking the connector shows in the menu.
void MainWindow::pollGamepad() {
    if (!client.running() || stopping || !frondFirmware::profile(runningDevice).frontend.clieGamepad) return;
    client.requestBackground("gamepad-state");
}
// The reply to gamepad or gamepad-state. The machine setting follows the core, so a session loaded
// with the other state keeps it on the next start; a pad the connector refused keeps the setting.
void MainWindow::gamepadReply(const QString& message) {
    const QString state = message.startsWith("attached") ? "attached" : message == "detached busy" ? "busy"
                        : message == "detached" ? "detached" : QString();
    if (state == gamepadState) return;
    gamepadState = state;
    const bool attached = state == "attached";
    if (!sessionPath.isEmpty() && (state == "attached" || state == "detached") &&
        (!runningPreferences.gamepadSet || runningPreferences.gamepad != attached)) {
        runningPreferences.gamepad = attached;
        runningPreferences.gamepadSet = true;
        if (const auto error = frondSessions::writePreferences(sessionPath, runningPreferences); !error.isEmpty()) failure(error);
    }
    refresh();
}
void MainWindow::barChosen(runningRules::Id id) {
    using runningRules::Id;
    // Each row does what its control does, so the menu and the panels always agree.
    switch (id) {
        case Id::Hold: holdToggle->click(); break;
        case Id::Keyboard: keyboard->click(); break;
        case Id::Gamepad:
            if (gamepadState == "attached" || gamepadState == "detached") send("gamepad", gamepadState == "attached" ? "off" : "on");
            break;
        case Id::Microphone: microphoneToggle->click(); break;
        case Id::Display: panels->open(2); break;
        case Id::Connections: panels->open(3); break;
        case Id::Controls: showControls(); break;
        case Id::Screenshot: screenshot(); break;
        case Id::HideBar: setBarShown(!runningBar->barShown()); break;
        case Id::Save: saveButton->click(); break;
        case Id::SaveCopy: saveCopyButton->click(); break;
        case Id::Log: logButton->click(); break;
        case Id::Reset: resetButton->click(); break;
        case Id::HardReset: hardResetButton->click(); break;
        case Id::SaveStop: stopButton->click(); break;
        case Id::FullScreen: toggleFullScreen(); break;
        case Id::SyncManager: showSyncManager(); break;
        case Id::Network: break;
    }
}
// Each key does what its bar button or menu row does; a control that is greyed out does nothing.
void MainWindow::runShortcut(runningRules::Shortcut what) {
    using runningRules::Shortcut;
    if (what == Shortcut::Quit) { close(); return; }
    if (!client.running()) return;
    const bool idle = client.available() && !busy && !stopping && exchangeStage == ExchangeStage::None;
    switch (what) {
        case Shortcut::Save: if (idle) barChosen(runningRules::Id::Save); break;
        case Shortcut::SaveCopy: if (idle) barChosen(runningRules::Id::SaveCopy); break;
        case Shortcut::SaveStop: stopButton->click(); break;
        case Shortcut::Install:
            if (idle && installDropAllowed()) emit appsPanel->installRequested();
            break;
        case Shortcut::Applications: togglePanel(0); break;
        case Shortcut::Card: togglePanel(1); break;
        case Shortcut::Display: togglePanel(2); break;
        case Shortcut::Connections: togglePanel(3); break;
        case Shortcut::Sound: soundToggle->click(); break;
        case Shortcut::HideBar: if (embedded) barChosen(runningRules::Id::HideBar); break;
        case Shortcut::Log: barChosen(runningRules::Id::Log); break;
        case Shortcut::Reset: barChosen(runningRules::Id::Reset); break;
        case Shortcut::Screenshot: screenshot(); break;
        case Shortcut::FullScreen: toggleFullScreen(); break;
        case Shortcut::Quit: break;
    }
}
// Sends the Record button's state to the core when it differs from what the core has. One request is
// in flight at a time; the reply sends the next change.
void MainWindow::sendVoiceKey() {
    if (voiceWanted == voiceSent || !client.available()) return;
    client.requestBackground("voice-key", voiceWanted ? "d" : "u");
}
void MainWindow::barPressed(RunningBar::Button button) {
    switch (button) {
        case RunningBar::Button::Stop: stopButton->click(); break;
        case RunningBar::Button::Applications: togglePanel(0); break;
        case RunningBar::Button::Card: togglePanel(1); break;
        case RunningBar::Button::Sync: startSync(); break;
        case RunningBar::Button::Sound: soundToggle->click(); break;
        case RunningBar::Button::Power: replay(runningRules::powerReplay(runningDevice), "power"); break;
        case RunningBar::Button::ForceStop: forceButton->click(); break;
    }
}
// Writes the replay file and hands it to the core. The core drops the microphone for a replay,
// so it is turned back on when the replay is loaded.
bool MainWindow::replay(const QString& lines, const QString& kind) {
    if (!client.available() || busy || stopping) return false;
    replayFiles = std::make_unique<QTemporaryDir>();
    QFile file(replayFiles->filePath("input.replay"));
    if (!replayFiles->isValid() || !file.open(QIODevice::WriteOnly) || file.write(lines.toUtf8()) < 0) {
        replayFiles.reset();
        failure(tr("Couldn't write the input file."));
        return false;
    }
    file.close();
    replayMicrophone = microphoneArmed; replayKind = kind;
    if (!send("input-replay", file.fileName())) { replayFiles.reset(); replayMicrophone = false; return false; }
    return true;
}
void MainWindow::screenshot() {
    const auto folder = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation) + "/Frond";
    if (!QDir().mkpath(folder)) return failure(tr("Couldn't make the folder %1.").arg(folder));
    const auto name = runningRules::screenshotName(QFileInfo(sessionPath).completeBaseName(),
                                                   QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss"));
    replayShot = name;
    replay(runningRules::snapshotReplay(folder + "/" + name), "screenshot");
}
QString MainWindow::sessionFolder() const {
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/frond/sessions";
}
QString MainWindow::firmwareRoot() const {
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/frond/firmware";
}
QString MainWindow::sessionFile() const {
    const auto* item = sessionList->currentItem();
    return item ? item->data(Qt::UserRole).toString() : QString();
}
frondSessions::Info MainWindow::infoFor(const QString& path) const { return frondSessions::describe(path); }

namespace {
// Draws its text on one line, cut with an ellipsis when the row is narrower.
class ElidedLabel : public QLabel {
 public:
    using QLabel::QLabel;
    QSize minimumSizeHint() const override { return {0, QLabel::sizeHint().height()}; }
 protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setPen(palette().color(isEnabled() ? QPalette::Active : QPalette::Disabled, foregroundRole()));
        painter.drawText(rect(), Qt::AlignVCenter | Qt::AlignLeft, fontMetrics().elidedText(text(), Qt::ElideRight, width()));
    }
};
}

// The session path with the folder resolved, as the settings keep it; the file need not exist.
static QString canonicalSession(const QString& path) {
    const QFileInfo file(path);
    const auto folder = file.dir().canonicalPath();
    return folder.isEmpty() ? file.absoluteFilePath() : folder + '/' + file.fileName();
}

// Rebuilds the list from the managed folder, keeping 'select' (else the current row) selected.
void MainWindow::refreshSessions(const QString& select) {
    const auto keep = select.isEmpty() ? sessionFile() : select;
    const QSignalBlocker blocked(sessionList);
    sessionList->clear();
    int row = 0, selectRow = -1;
    for (const auto& info : frondSessions::list(sessionFolder())) {
        if (!info.old && !QFileInfo::exists(frondSessions::preferencesPath(info.path))) {
            QLockFile lock(info.path + ".lock"); lock.setStaleLockTime(0);
            if (frondSessions::tryLockSession(lock, info.path)) {
                frondSessions::Preferences prefs;
                loadPreferences(info.path, frondFirmware::deviceFromId(info.device), &prefs);
            }
        }
        const auto device = frondFirmware::deviceFromId(info.device);
        const auto label = info.old && device == frondFirmware::Device::automatic ? QString() : frondFirmware::deviceName(device);
        QStringList parts;
        if (!label.isEmpty()) parts << label;
        if (info.old) parts << tr("Saved by an older Frond");
        else if (info.saved) parts << tr("Saved %1").arg(QLocale().toString(info.when, QLocale::ShortFormat))
                                   << QLocale().formattedDataSize(info.size);
        else parts << tr("Not saved");
        // "<device> · Saved <date> · <size>"
        const auto detail = parts.join(QString::fromUtf8(" · "));
        auto* item = new QListWidgetItem(sessionList);
        item->setData(Qt::UserRole, info.path);
        item->setData(Qt::UserRole + 1, info.old);
        item->setToolTip(info.path);
        auto* line = new QWidget;
        auto* box = new QHBoxLayout(line);
        box->setContentsMargins(4, 2, 2, 2);
        auto* text = new QVBoxLayout;
        text->setSpacing(0);
        auto* name = new ElidedLabel(info.name, line);
        name->setObjectName("sessionName");
        auto nameFont = name->font(); nameFont.setBold(true); name->setFont(nameFont);
        auto* second = new ElidedLabel(detail, line);
        second->setObjectName("sessionDetail");
        if (info.old) { name->setEnabled(false); second->setEnabled(false); }
        else frondDimText::dim(second);
        name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        second->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        text->addWidget(name); text->addWidget(second);
        box->addLayout(text, 1);
        auto* more = new QPushButton(QString::fromUtf8("…"), line);
        more->setObjectName("rowMenu");
        more->setToolTip(tr("More"));
        more->setFixedWidth(32);
        more->setMenu(rowMenu(info.path, more));
        box->addWidget(more);
        item->setSizeHint(QSize(0, line->sizeHint().height() + 6));
        sessionList->setItemWidget(item, line);
        if (info.path == keep) selectRow = row;
        row++;
    }
    if (selectRow < 0 && row > 0) selectRow = 0;
    if (selectRow >= 0) sessionList->setCurrentRow(selectRow);
    sessionList->setVisible(row > 0);
    emptyNote->setVisible(row == 0);
    refresh();
}
// Rename, Export and Delete for one session; each action looks the session up again when used.
QMenu* MainWindow::rowMenu(const QString& path, QWidget* parent) {
    const auto info = infoFor(path);
    auto* menu = new QMenu(parent);
    auto* edit = menu->addAction(tr("Edit settings…"), this, [this, path] { QTimer::singleShot(0, this, [this, path] { editSession(path); }); });
    edit->setObjectName("editSession");
    edit->setEnabled(!info.old && !client.running() && !busy && !frondSessions::inUse(path));
    auto* rename = menu->addAction(tr("Rename…"), this, [this, path] { QTimer::singleShot(0, this, [this, path] { renameSession(path); }); });
    rename->setObjectName("renameSession"); rename->setEnabled(!info.old);
    auto* duplicate = menu->addAction(tr("Duplicate"), this, [this, path] { QTimer::singleShot(0, this, [this, path] { duplicateSession(path); }); });
    duplicate->setObjectName("duplicateSession");
    const bool zaurus = frondFirmware::isZaurus(frondFirmware::deviceFromId(info.device));
    duplicate->setEnabled(!info.old && !client.running() && !busy && !frondSessions::inUse(path));
    auto* exportAction = menu->addAction(tr("Export…"), this, [this, path] { QTimer::singleShot(0, this, [this, path] { exportSession(path); }); });
    exportAction->setObjectName("exportSession");
    exportAction->setEnabled(info.saved && !info.old && (!zaurus || (!client.running() && !busy && !frondSessions::inUse(path))));
    auto* remove = menu->addAction(tr("Delete"), this, [this, path] { QTimer::singleShot(0, this, [this, path] { deleteSession(path); }); });
    remove->setObjectName("deleteSession");
    return menu;
}
frondSessions::Preferences MainWindow::defaultPreferences(frondFirmware::Device device) const {
    const frondSessions::Preferences fresh;
    const auto scale = fittingScaleQuarters(device, fresh.showKeyboard, fresh.jogControls);
    frondSessions::Preferences prefs{std::clamp(settings.value("windowScale", scale).toInt(), 4, 8),
            settings.value("smoothLcd", false).toBool(), settings.value("audio", true).toBool(),
            settings.value("fastAudio", false).toBool()};
    // A new machine starts with its peripherals off.
    prefs.peripheralsSet = true;
    prefs.fastEngine = frondFirmware::coreDefaultsFast(device) && !frondFirmware::isZaurus(device);
    return prefs;
}
void MainWindow::migratePeripherals(frondSessions::Preferences* prefs) {
    if (prefs->peripheralsSet) return;
    auto mode = [this](const char* key, const char* portKey, int port) {
        const auto value = settings.value(key, "off").toString();
        return value == "tcp" ? "tcp:" + QString::number(settings.value(portKey, port).toInt()) : value == "pty" ? value : QStringLiteral("off");
    };
    prefs->serial = mode("serialMode", "serialPort", 5023);
    prefs->usb = mode("usbMode", "usbPort", 5024);
    prefs->infrared = mode("irdaMode", "irdaPort", 5030);
    const auto socket = settings.value("bluetoothSocket").toString();
    prefs->bluetooth = settings.value("bluetoothEnabled", false).toBool() && !socket.isEmpty() ? "socket:" + socket : QStringLiteral("off");
    prefs->peripheralsSet = true;
}
void MainWindow::savePeripherals() {
    if (sessionPath.isEmpty()) return;
    runningPreferences.peripheralsSet = true;
    if (const auto error = frondSessions::writePreferences(sessionPath, runningPreferences); !error.isEmpty()) failure(error);
}
QString MainWindow::loadPreferences(const QString& path, frondFirmware::Device device, frondSessions::Preferences* prefs) {
    if (frondSessions::readPreferences(path, prefs)) {
        if (prefs->peripheralsSet) return {};
        migratePeripherals(prefs);
        return frondSessions::writePreferences(path, *prefs);
    }
    if (QFileInfo::exists(frondSessions::preferencesPath(path))) return tr("Couldn't read the machine settings.");
    *prefs = defaultPreferences(device);
    // New machines write their settings when added, so a missing file is a machine from before the
    // choice: it keeps the controls left of the screen and takes the old global peripherals.
    prefs->jogControls = frondSessions::JogControls::screen;
    prefs->peripheralsSet = false;
    migratePeripherals(prefs);
    return frondSessions::writePreferences(path, *prefs);
}
void MainWindow::editSession(const QString& path) {
    if (client.running() || busy) return;
    const auto info = infoFor(path);
    if (info.old) return;
    QLockFile lock(path + ".lock"); lock.setStaleLockTime(0);
    if (!frondSessions::tryLockSession(lock, path)) return failure(tr("This session is open in another Frond."));
    frondSessions::Preferences prefs;
    const auto device = frondFirmware::deviceFromId(info.device);
    if (const auto error = loadPreferences(path, device, &prefs); !error.isEmpty()) return failure(error);
    MachineSettingsDialog dialog(device, prefs, this);
    {
        const auto protocol = frondDesktopSync::protocol(device);
        const bool hotSync = frondDesktopSync::available(protocol) && protocol == frondDesktopSync::Protocol::hotSync;
        dialog.controls->offerSync(frondDesktopSync::cradleHotSync(device), hotSync && !irSyncRefused.contains(canonicalSession(path)));
    }
    if (frondDesktopSync::available(frondDesktopSync::protocol(device))) {
        auto* sync = new QPushButton(tr("Sync settings…"), &dialog);
        sync->setObjectName("machineSyncSettings");
        auto* layout = qobject_cast<QVBoxLayout*>(dialog.layout());
        layout->insertWidget(layout->count() - 1, sync, 0, Qt::AlignLeft);
        connect(sync, &QPushButton::clicked, &dialog, [this, path, &dialog] { editSyncSettings(path, &dialog); });
    }
    if (dialog.exec() != QDialog::Accepted) return;
    // The dialog doesn't edit the game controller; the file's current value stays, whatever the
    // dialog was opened with.
    auto values = dialog.controls->values();
    frondSessions::Preferences current;
    if (loadPreferences(path, device, &current).isEmpty()) {
        values.gamepad = current.gamepad;
        values.gamepadSet = current.gamepadSet;
    }
    if (const auto error = frondSessions::writePreferences(path, values); !error.isEmpty()) failure(error);
}
void MainWindow::renameSession(const QString& path) {
    const auto info = infoFor(path);
    bool ok;
    const auto name = QInputDialog::getText(this, tr("Rename"), tr("Name"), QLineEdit::Normal, info.name, &ok);
    if (!ok) return;
    // Resolved before the rename, while the session's folder still exists.
    const auto before = canonicalSession(path);
    const auto error = frondSessions::rename(sessionFolder(), info, name);
    if (!error.isEmpty()) return failure(error);
    const auto renamed = frondSessions::filePath(sessionFolder(), frondSessions::cleanName(name));
    if (settings.value("lastSession").toString() == before)
        settings.setValue("lastSession", canonicalSession(renamed));
    refreshSessions(renamed);
}
// A running or open machine can't be duplicated; stop it first. A machine with a card asks once
// what the copy gets: the same card linked (first), a copy of it, or no card.
void MainWindow::duplicateSession(const QString& path) {
    if (client.running() || busy) return;
    const auto info = infoFor(path);
    auto choice = frondSessions::CardChoice::copy;
    if (info.saved && !info.old) {
        const auto dir = frondSessions::machineDirOf(info.path);
        frondCards::reconcile(sessionFolder());
        // Each slot's card, held or linked; Copy needs every one of them in the machine.
        QStringList names;
        bool holds = true;
        for (int n = 0; n < frondCards::slotCount; ++n) {
            const auto slot = frondCards::readSlot(dir, n);
            const auto name = frondCards::cardNameOf(sessionFolder(), dir, n);
            const bool in = !frondCards::cardFileIn(dir, n).isEmpty() && !slot.card.isEmpty();
            if (name.isEmpty() || (!in && slot.link.isEmpty())) continue;
            names << name;
            holds &= in;
        }
        const auto cardName = names.join(tr(" and "));
        if (!names.isEmpty()) {
            QDialog dialog(this);
            dialog.setObjectName("duplicateCard");
            dialog.setWindowTitle(tr("Duplicate %1").arg(info.name));
            auto* layout = new QVBoxLayout(&dialog);
            auto* link = new QRadioButton(tr("Link %1").arg(cardName), &dialog);
            link->setObjectName("duplicateLink");
            auto* copy = new QRadioButton(tr("Copy %1").arg(cardName), &dialog);
            copy->setObjectName("duplicateCopy");
            auto* none = new QRadioButton(tr("No card"), &dialog);
            none->setObjectName("duplicateNone");
            auto* clause = new QLabel(&dialog);
            clause->setObjectName("duplicateClause");
            clause->setWordWrap(true);
            for (auto* r : {link, copy, none}) layout->addWidget(r);
            layout->addWidget(clause);
            copy->setVisible(holds);
            link->setChecked(true);
            QStringList copyNames;
            for (const auto& name : names) copyNames << frondCards::freeCardName(frondCards::libraryFor(sessionFolder()), name);
            const auto copyName = copyNames.join(tr(" and "));
            auto update = [&] {
                clause->setText(link->isChecked() ? tr("The copy shares %1 with %2.").arg(cardName, info.name)
                                : copy->isChecked() ? (names.size() > 1 ? tr("The copy gets its own cards, %1.") : tr("The copy gets its own card, %1.")).arg(copyName)
                                                    : frondFirmware::isZaurus(frondFirmware::deviceFromId(info.device))
                                                        ? tr("The copy has no SD card.") : tr("The copy has no card."));
            };
            for (auto* r : {link, copy, none}) connect(r, &QRadioButton::toggled, &dialog, update);
            update();
            auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
            buttons->button(QDialogButtonBox::Ok)->setText(tr("Duplicate"));
            layout->addWidget(buttons);
            connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
            connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
            if (dialog.exec() != QDialog::Accepted) return;
            choice = link->isChecked() ? frondSessions::CardChoice::link
                   : copy->isChecked() ? frondSessions::CardChoice::copy : frondSessions::CardChoice::none;
        }
    }
    QProgressDialog dialog(tr("Duplicating %1…").arg(info.name), tr("Cancel"), 0, 1000, this);
    dialog.setObjectName("duplicateProgress");
    dialog.setWindowModality(Qt::WindowModal);
    dialog.setMinimumDuration(500);
    dialog.setValue(0);
    QString name;
    const auto error = frondSessions::duplicate(sessionFolder(), info, &name, [&](qint64 done, qint64 total) {
        dialog.setValue(total > 0 ? int(done * 1000 / total) : 0);
        QCoreApplication::processEvents();
        return !dialog.wasCanceled();
    }, choice);
    const bool cancelled = dialog.wasCanceled();
    dialog.close();
    if (!error.isEmpty() && !cancelled) failure(error);
    refreshSessions(error.isEmpty() ? frondSessions::filePath(sessionFolder(), name) : QString());
    if (cardsWindow) cardsWindow->refresh();
}
void MainWindow::exportSession(const QString& path) {
    const auto info = infoFor(path);
    if (!info.saved) return;
    const bool zaurus = frondFirmware::isZaurus(frondFirmware::deviceFromId(info.device));
    if (zaurus && (client.running() || busy)) return;
    const auto target = outputFile(tr("Export"), tr("Frond sessions (*.frond)"), info.name + ".frond");
    if (target.isEmpty()) return;
    if (!confirmReplace(frondSessions::exportDestDir(target))) return;
    // Copying and packing a T|X takes a couple of seconds, so it runs on a worker behind a progress
    // dialog. The session's lock is held for it, so Cards greys its media as for a running machine;
    // one locked already is running, and Cards greys it anyway.
    QLockFile hold(info.path + ".lock");
    hold.setStaleLockTime(0);
    const bool held = !zaurus && frondSessions::tryLockSession(hold, info.path);
    if (held && cardsWindow) cardsWindow->refresh();
    const auto error = runCardJob(this, tr("Exporting %1…").arg(info.name), [&](const frondSessions::CopyProgress& progress) {
        if (exportHook) exportHook();
        return frondSessions::exportFile(info, target, progress);
    });
    if (held) hold.unlock();
    if (cardsWindow) cardsWindow->refresh();
    if (error == frondSessions::cancelledText()) return;
    if (!error.isEmpty()) failure(error);
    else notify(tr("Session exported to %1.").arg(frondSessions::exportDestDir(target)));
}
void MainWindow::deleteSession(const QString& path) {
    const auto info = infoFor(path);
    // A card in the machine goes back to Cards; the dialog says so.
    QString question = tr("Delete %1?").arg(info.name);
    if (frondFirmware::isZaurus(frondFirmware::deviceFromId(info.device)) &&
        QFileInfo::exists(frondSessions::machineDirOf(path) + '/' + frondSessions::zaurusExternalCf)) {
        question += ' ' + tr("Its external CF image will also be deleted.");
    }
    if (info.saved && !info.old) {
        const auto dir = frondSessions::machineDirOf(info.path);
        frondCards::reconcile(sessionFolder());
        quint32 version = 0;
        frondCards::descriptorsOf(info.path, &version);
        QStringList held;
        for (int n = 0; n < frondCards::slotCount; ++n)
            if (!frondCards::cardFileIn(dir, n).isEmpty() && !frondCards::readSlot(dir, n).card.isEmpty())
                held << frondCards::cardNameOf(sessionFolder(), dir, n);
        if (held.size() > 1)
            question += ' ' + tr("Its cards %1 stay in Cards.").arg(held.join(tr(" and ")));
        else if (!held.isEmpty())
            question += ' ' + tr("Its card %1 stays in Cards.").arg(held.first());
        else if (version == 6 && frondCards::v6HasCard(info.path))
            question += ' ' + tr("Its card stays in Cards.");
    }
    if (QMessageBox::question(this, tr("Delete"), question,
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) return;
    const auto last = canonicalSession(path);
    const auto error = runCardJob(this, tr("Deleting %1…").arg(info.name), [&](const frondSessions::CopyProgress& progress) {
        return frondSessions::remove(info, progress);
    });
    if (cardsWindow) cardsWindow->refresh();
    if (!error.isEmpty()) failure(error);
    else if (settings.value("lastSession").toString() == last) settings.remove("lastSession");
    refreshSessions();
}
QString MainWindow::importSession(const QString& path) {
    QString name;
    const auto folder = sessionFolder();
    // A packed NAND is unpacked and checked on a worker behind a progress dialog.
    const auto error = runCardJob(this, tr("Importing the session…"), [&](const frondSessions::CopyProgress& progress) {
        return frondSessions::importFile(folder, path, &name, progress);
    });
    if (error.isEmpty()) refreshSessions(frondSessions::filePath(sessionFolder(), name));
    // An open Cards window lists the imported machine's card.
    if (cardsWindow) {
        frondCards::reconcile(sessionFolder());
        cardsWindow->refresh();
    }
    return error;
}
void MainWindow::importSessionDialog() {
    if (client.running()) return;
    const auto path = QFileDialog::getOpenFileName(this, tr("Import session"), {}, tr("Frond sessions (*.frond *.session *.zip);;All files (*)"));
    if (path.isEmpty()) return;
    const auto error = importSession(path);
    if (error == frondSessions::cancelledText()) return;
    if (!error.isEmpty()) failure(error);
    else notify(tr("Session imported."));
}
void MainWindow::showFirmware(frondFirmware::Device device) {
    FirmwareDialog dialog(firmwareRoot(), device, this);
    dialog.exec();
}
// True once the device's firmware is stored, asking for it through the Firmware dialog if not.
bool MainWindow::ensureFirmware(frondFirmware::Device device) {
    if (frondFirmware::ready(firmwareRoot(), device)) return true;
    FirmwareDialog dialog(firmwareRoot(), device, this);
    if (dialog.exec() != QDialog::Accepted) return false;
    if (frondFirmware::ready(firmwareRoot(), device)) return true;
    failure(tr("That firmware is for the %1. The %2 still needs its own.")
                .arg(frondFirmware::deviceName(dialog.imported()), frondFirmware::deviceName(device)));
    return false;
}
void MainWindow::addDevice() {
    if (client.running() || busy) return;
    const auto selected = sessionFile().isEmpty() ? frondFirmware::Device::automatic
        : frondFirmware::deviceFromId(infoFor(sessionFile()).device);
    const auto prefs = defaultPreferences(selected);
    FirmwareDialog dialog(firmwareRoot(), selected, this, &prefs, !settings.contains("windowScale"));
    dialog.offerCards(sessionFolder());
    if (dialog.exec() != QDialog::Accepted) return;
    const auto device = dialog.imported();
    if (frondFirmware::isZaurus(device)) {
        QString path;
        if (const auto error = dialog.storeZaurus(path); !error.isEmpty()) return failure(error);
        refreshSessions(path);
        startSession(infoFor(path));
        return;
    }
    const auto chosenCards = dialog.chosenCards();
    settings.setValue("recentDevices", frondFirmware::pushRecentDevice(
        settings.value("recentDevices").toStringList(), frondFirmware::deviceId(device)));
    const auto name = frondSessions::reserve(sessionFolder(), frondFirmware::deviceName(device), frondFirmware::deviceId(device));
    if (name.isEmpty())
        return failure(tr("Could not create the session storage directory."));
    const auto path = frondSessions::filePath(sessionFolder(), name);
    QLockFile lock(path + ".lock"); lock.setStaleLockTime(0);
    if (!frondSessions::tryLockSession(lock, path)) return failure(tr("This session is open in another Frond."));
    if (const auto error = frondSessions::writePreferences(path, dialog.machineSettings->values()); !error.isEmpty()) {
        QFile::remove(frondSessions::markerPath(path));
        return failure(error);
    }
    lock.unlock();
    refreshSessions(path);
    startSession(infoFor(path));
    if (client.running()) startCards = chosenCards;
}
// The command line and resume: a session file anywhere. One outside the managed folder runs
// from a new folder in it and is saved there.
void MainWindow::openSession(const QString& path, bool launchNow) {
    startupHandled = true;
    if (client.running()) return;
    if (!launchNow) {
        const auto error = importSession(QFileInfo(path).absoluteFilePath());
        if (!error.isEmpty() && error != frondSessions::cancelledText()) failure(error);
        return;
    }
    if (!QDir().mkpath(sessionFolder())) return failure(tr("Could not create the session storage directory."));
    const auto resolved = frondSessions::locate(sessionFolder(), QFileInfo(path).absoluteFilePath());
    const auto source = QFileInfo(resolved).canonicalFilePath();
    if (source.isEmpty() || !(QFileInfo(source).isFile() || QFileInfo(source).isDir()))
        return failure(tr("Choose an existing session file."));
    // Compare canonical paths so an XDG data directory symlink does not clone on every resume.
    const auto managedRoot = QFileInfo(sessionFolder()).canonicalFilePath();
    const auto load = QFileInfo(source).isDir() ? frondSessions::sessionFrondIn(source) : source;
    const auto header = frondSessions::readHeader(load);
    auto device = frondFirmware::deviceFromId(header.device);
    if (frondFirmware::isZaurus(device)) {
        if (!source.startsWith(managedRoot + '/')) {
            QString name;
            const auto error = runCardJob(this, tr("Importing the session…"), [&](const frondSessions::CopyProgress& progress) {
                return frondSessions::importFile(managedRoot, source, &name, progress);
            });
            if (!error.isEmpty()) {
                if (error != frondSessions::cancelledText()) failure(error);
                return;
            }
            const auto imported = frondSessions::filePath(managedRoot, name);
            refreshSessions(imported);
            startSession(infoFor(imported));
        } else {
            startSession(infoFor(load));
        }
        return;
    }
    if (device == frondFirmware::Device::automatic) device = frondFirmware::Device::tx;
    if (!QFileInfo(coreFor(device)).isExecutable()) return failure(tr("The Frond emulator executable could not be found. Reinstall Frond or build both desktop and core targets."));
    QString target = load;
    QStringList arguments{load};
    bool reserved = false;
    if (!source.startsWith(managedRoot + '/')) {
        // The marker holds the new name until the first save, so no other Frond takes it. The core
        // copies or extracts the cards into that folder and runs from there, so the original
        // and the folder around it stay as they were.
        const auto name = frondSessions::reserve(managedRoot, frondFirmware::deviceName(device), frondFirmware::deviceId(device));
        if (name.isEmpty()) return failure(tr("Could not create the session storage directory."));
        target = frondSessions::filePath(managedRoot, name);
        arguments << "--work-folder" << frondSessions::machineDir(managedRoot, name);
        QFile work(frondSessions::workPath(target));
        if (!work.open(QIODevice::WriteOnly)) {
            QFile::remove(frondSessions::markerPath(target));
            frondSessions::removeMachineFolder(frondSessions::machineDirOf(target));
            return failure(tr("Could not create the session storage directory."));
        }
        reserved = true;
    }
    launch(target, arguments, device);
    if (reserved && !busy) {
        QFile::remove(frondSessions::markerPath(target));
        QFile::remove(frondSessions::preferencesPath(target));
        frondSessions::removeMachineFolder(frondSessions::machineDirOf(target));
    }
    refreshSessions();
}
QString MainWindow::coreFor(frondFirmware::Device device) const {
    return frondFirmware::runs68k(device) ? core68k : core;
}
void MainWindow::start() {
    if (client.running()) return;
    startupHandled = true;
    const auto path = sessionFile();
    if (path.isEmpty()) return;
    startSession(infoFor(path));
}
void MainWindow::startSession(const frondSessions::Info& info) {
    if (client.running() || info.old) return;
    startupHandled = true;
    const auto device = frondFirmware::deviceFromId(info.device);
    if (!QFileInfo(coreFor(device)).isExecutable()) return failure(tr("The Frond emulator executable could not be found. Reinstall Frond or build both desktop and core targets."));
    QStringList arguments;
    if (info.saved) {
        const auto source = QFileInfo(info.path).canonicalFilePath();
        if (source.isEmpty()) return failure(tr("Choose an existing session file."));
        arguments << source;
    } else if (!frondFirmware::isZaurus(device)) {
        if (!ensureFirmware(device)) return;
        arguments << "--device" << frondFirmware::deviceId(device) << frondFirmware::storedPrimaryFirmware(firmwareRoot(), device);
        if (!frondFirmware::storedNand(firmwareRoot(), device).isEmpty())
            arguments << "--nand" << frondFirmware::storedNand(firmwareRoot(), device);
        if (frondFirmware::storedAnyFirmware(firmwareRoot(), device)) arguments << "--any-firmware";
    }
    if (!QDir().mkpath(sessionFolder())) return failure(tr("Could not create the session storage directory."));
    const auto folder = frondSessions::machineDirOf(canonicalSession(info.path));
    if (frondFirmware::isZaurus(device)) {
        const QFileInfo cf(folder + '/' + frondSessions::zaurusCf);
        const bool microdrive = frondFirmware::hasZaurusMicrodrive(device);
        if (microdrive && (!cf.isFile() || cf.isSymLink())) return failure(tr("The machine's internal CF image is missing."));
        if (!info.saved) {
            const auto backup = folder + '/' + frondSessions::zaurusNand;
            if (!QFileInfo(backup).isFile()) return failure(tr("The machine's Zaurus NAND backup is missing."));
            arguments << "--device" << frondFirmware::deviceId(device) << backup;
            const auto prom = folder + '/' + frondSessions::zaurusProm;
            if (QFileInfo(prom).isFile()) arguments << "--spitz-prom" << prom;
        }
        if (microdrive) arguments << "--microdrive" << cf.absoluteFilePath() << "--microdrive-writable";
    }
    // A new machine runs in its own folder, where cards above 128 MB live until the first save.
    if (!info.saved) {
        if (!QDir().mkpath(folder)) return failure(tr("Could not create the session storage directory."));
        if (QFileInfo(folder).canonicalFilePath() != QFileInfo(sessionFolder()).canonicalFilePath())
            arguments << "--work-folder" << folder;
    }
    launch(canonicalSession(info.path), arguments, device);
}
// Starts the core on 'arguments' (the session file or the firmware) and saves to 'target'.
void MainWindow::launch(const QString& target, QStringList arguments, frondFirmware::Device startDevice) {
    sessionPath = target;
    holdKnown = holdOn = false;
    gamepadState.clear();
    cradleSetting.clear();
    cradleStartupPending = false;
    zaurusLid->setCurrentIndex(-1);
    zaurusRemoteRelease->stop();
    zaurusRemoteState.clear();
    zaurusRemoteKey.clear();
    const auto caps = frondFirmware::capabilities(startDevice);
    const bool m68k = frondFirmware::runs68k(startDevice);
    if (m68k) {
        // frond-68k runs from the one session file and has no NAND or card folder.
        for (const auto* option : {"--nand", "--work-folder"})
            for (int i = arguments.indexOf(option); i >= 0; i = arguments.indexOf(option))
                arguments.remove(i, std::min<qsizetype>(2, arguments.size() - i));
    }
    sessionLock = std::make_unique<QLockFile>(sessionPath + ".lock");
    sessionLock->setStaleLockTime(0);
    if (!sessionLock->tryLock()) {
        sessionLock.reset();
        return failure(tr("This working session is already open, or its lock file could not be created."));
    }
    // A core left running by a Frond that stopped still holds the session while it saves.
    if (frondSessions::coreRunning(sessionPath)) {
        sessionLock.reset();
        return failure(tr("The device that last ran this session is still saving it. Try again in a moment."));
    }
    if (!QFileInfo::exists(frondSessions::preferencesPath(target)) && !arguments.isEmpty() &&
        frondSessions::readPreferences(arguments.first(), &runningPreferences)) {
        if (const auto error = frondSessions::writePreferences(target, runningPreferences); !error.isEmpty()) {
            sessionLock.reset(); return failure(error);
        }
    }
    if (const auto error = loadPreferences(target, startDevice, &runningPreferences); !error.isEmpty()) {
        sessionLock.reset(); return failure(error);
    }
    runningDevice = startDevice == frondFirmware::Device::automatic ? frondFirmware::Device::tx : startDevice;
    const bool dana = frondFirmware::isDana(startDevice);
    danaControls->setValues(runningPreferences.danaView);
    danaView.configure(dana, runningPreferences.danaView, devicePixelRatioF());
    if (dana) arguments << "--dana-view" << frondDana::argument(runningPreferences.danaView, devicePixelRatioF());
    loadSerialSettings(); loadUsbSettings(); loadIrdaSettings(); loadBluetoothSettings();
    syncMachineId.clear(); syncMachineError.clear(); syncRunning = false;
    if (frondDesktopSync::available(frondDesktopSync::protocol(startDevice))) {
        syncMachineId = frondDesktopSync::machineId(target, syncMachineError);
        if (!syncMachineId.isEmpty()) arguments << "--sync-machine" << syncMachineId;
    }
    if (syncMachineId.isEmpty()) {
        if (serial->currentData() == "sync") serial->setCurrentIndex(serial->findData("off"));
        if (usb->currentData() == "sync") usb->setCurrentIndex(usb->findData("off"));
        if (irda->currentData() == "sync") irda->setCurrentIndex(irda->findData("off"));
    }
    if (caps.serial && serialArgument() != "off") arguments << "--serial" << serialArgument();
    // Calls to the HotSync number go to the machine's Sync Manager profile, or to a PTY without one.
    if (caps.modem && frondFirmware::runs68k(startDevice)) arguments << "--modem-sync" << modemSyncArgument();
    if (caps.usb && usbArgument() != "off") arguments << "--usb" << usbArgument();
    if(caps.infrared && irdaArgument()!="off")arguments << "--irda" << irdaArgument();
    // This Frond and connections start off: the hub listens first, then bluetooth-mode points the core at it.
    bluetoothCore = caps.bluetooth && !bluetoothViaHub() ? bluetoothArgument() : QStringLiteral("off");
    bluetoothCoreChoice = bluetoothCore == "off" ? QStringLiteral("off") : bluetoothChoice();
    bluetoothSent.clear(); bluetoothListening = false; bluetoothAttach = {};
    if (bluetoothCore != "off") arguments << "--bluetooth" << bluetoothCore;
    bluetoothLinkText = caps.bluetooth && bluetoothChoice().startsWith("link:") && !frondLink::knownLink(bluetoothChoice())
        ? tr("Bluetooth: Unknown connection") : QString();
    irdaLinkText = caps.infrared && irdaChoice().startsWith("link:") && !frondLink::knownLink(irdaChoice())
        ? tr("Infrared: Unknown connection") : QString();
    serialLinkText = caps.serial && serialChoice().startsWith("link:") && !frondLink::knownLink(serialChoice())
        ? tr("Serial: Unknown connection") : QString();
    soundToggle->setChecked(caps.sound && runningPreferences.audio);
    if (!caps.sound || !runningPreferences.audio) arguments << "--no-sound";
    if (!runningPreferences.rumble) arguments << "--no-rumble";
    controllerMapUnsent.clear();
    appActiveUnsent = QGuiApplication::applicationState() == Qt::ApplicationActive ? "on" : "off";
    if (runningPreferences.controllerMapSet && !runningPreferences.controllerMap.isEmpty())
        arguments << "--controller-map" << runningPreferences.controllerMap;
    if (frondFirmware::profile(startDevice).board == DeviceBoard5::imx1Zodiac)
        arguments << frondSessions::musicArguments(runningPreferences) << frondSessions::directStickArguments(runningPreferences);
    // Nothing is known about this machine yet; the core's answer to battery-state sets it right.
    batteryKnown = batterySupported = false;
    batteryChargingSupported = true;
    // The core starts, or reopens a saved machine, with the host's level now, not the default until the first read.
    if (runningPreferences.batteryMode == "host") hostBattery = frondBattery::readHost();
    batterySent = batterySpec();
    arguments << "--battery" << batterySent;
    if (runningPreferences.headphonesIn && (frondFirmware::isZaurus(runningDevice) ||
                                            deviceProfileHasPalmBoardInputs5(int(runningDevice))))
        arguments << "--headphones-in";
    const auto sourceSession = !arguments.isEmpty() && !arguments.first().startsWith("--") ? arguments.first() : QString();
    powerSupported = frondAudio::powerButtonSupported(startDevice, sourceSession, frondFirmware::storedPrimaryFirmware(firmwareRoot(), startDevice));
    if (!m68k && runningPreferences.fastAudio) {
        const auto option = frondAudio::lowLatencyOption(startDevice, sourceSession,
            frondFirmware::storedPrimaryFirmware(firmwareRoot(), startDevice));
        if (!option.isEmpty()) arguments << option;
    }
    // Draw a 160-pixel Palm LCD at twice its pixel size at 1×.
    const auto& lcd = frondFirmware::profile(startDevice).frontend;
    const bool lowRes = lcd.width == 160 || (m68k && lcd.height == 160);
    arguments << "--window-scale" << QString::number(runningPreferences.scale / (lowRes ? 2.0 : 4.0));
    // The Palm's window follows Frond's window when it is embedded.
    embedWanted = runningRules::embedPossible(QGuiApplication::platformName(), qEnvironmentVariableIsSet("FROND_TRY_EMBED"));
    embedTried = embedded = false;
    // fit, so the Palm takes the window's size at the quarter steps too; whole would floor 1.25x to 1x.
    if (embedWanted) arguments << "--window-fit" << "fit" << "--window-hidden";
    runningBar->setBarShown(runningPreferences.barShown);
    if (runningPreferences.smooth) arguments << "--smooth-lcd";
    if (m68k) {
        if (runningPreferences.contrastSet && frondFirmware::lcdContrast(startDevice))
            arguments << "--contrast" << QString::number(runningPreferences.contrast);
    } else if (runningPreferences.fastEngine) arguments << "--engine" << "fast";
    else if (frondFirmware::coreDefaultsFast(startDevice)) arguments << "--engine" << "exact";
    if (const auto speed = frondSessions::speedForCore(runningPreferences, m68k); speed != "original") arguments << "--speed" << speed;
    {
        const QSignalBlocker blocked(contrast);
        contrast->setValue(runningPreferences.contrast);
    }
    if (runningRules::traitsFor(startDevice).keyboardChoice && !runningPreferences.showKeyboard)
        arguments << "--hide-keyboard";
    if (startDevice == frondFirmware::deviceFromId("psion-revo-plus"))
        arguments << "--psion-model" << (runningPreferences.mako ? "mako" : "revo-plus");
    if (frondSessions::jogControlsShown(frondFirmware::profile(startDevice).frontend))
        arguments << "--jog-controls" << frondSessions::jogControlsName(runningPreferences.jogControls);
    if (frondSessions::jogLandscapeShown(frondFirmware::profile(startDevice).frontend))
        arguments << "--jog-controls-landscape" << frondSessions::jogLandscapeName(runningPreferences.jogLandscape);
    // The machine's game controller setting wins over the session's at start.
    if (frondFirmware::profile(startDevice).frontend.clieGamepad && runningPreferences.gamepadSet)
        arguments << "--gamepad" << (runningPreferences.gamepad ? "on" : "off");
    // A saved machine in the managed folder: its slot (a linked card it takes now) gives the card
    // flags. frond-68k takes its cards by path once it runs (firstStartPending), and first the
    // cards an older Frond kept in dana-cards/ move into the machine and Cards.
    finalSaved = false; linkedWatcher.reset(); linkedWatcherId.clear(); linkedHolder.clear(); cardMove = {};
    linked2Watcher.reset(); linked2WatcherId.clear(); cardSlot = 0; secondStartPending = false;
    firstStartPending = frondFirmware::linkedCards(startDevice);
    const auto machine = frondSessions::machineDirOf(target);
    if ((!m68k || frondFirmware::linkedCards(startDevice)) && !sourceSession.isEmpty() &&
        QFileInfo(sourceSession).canonicalFilePath() == QFileInfo(target).canonicalFilePath() &&
        QFileInfo(frondCards::sessionsOf(machine)).canonicalFilePath() == QFileInfo(sessionFolder()).canonicalFilePath()) {
        if (m68k)
            frondCards::moveLinkedIn(sessionFolder(), machine,
                                     QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/dana-cards"));
        QString cardRecoveryError;
        arguments << frondCards::takeAtStart(sessionFolder(), machine, &linkedHolder, nullptr, m68k, &cardRecoveryError);
        if (!cardRecoveryError.isEmpty()) {
            sessionLock.reset();
            firstStartPending = false;
            return failure(cardRecoveryError);
        }
        for (int n = 0; n < frondCards::slotCount; ++n) {
            const auto slot = frondCards::readSlot(machine, n);
            if (slot.link.isEmpty() || !frondCards::cardFileIn(machine, n).isEmpty()) continue;
            (n ? linked2WatcherId : linkedWatcherId) = slot.link;
            (n ? linked2Watcher : linkedWatcher) = std::make_unique<frondCards::FreeWatcher>(frondCards::libraryFor(sessionFolder()), slot.link,
                                                                                         [this](bool) { refresh(); });
        }
    } else if (frondFirmware::linkedCards(startDevice)) {
        arguments << frondCards::outsideArguments(arguments.value(0), sessionFolder(),
                                                 QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/dana-cards"));
    }
    if (frondFirmware::isZaurus(startDevice) && frondSessions::zaurusCfSwapOf(machine) && !arguments.contains("--card-swap"))
        arguments << "--card-swap";
    // If Frond goes without stopping the Palm, the core saves the working session itself.
    arguments << "--save-on-disconnect" << QFileInfo(target).absoluteFilePath();
    stopping = closeAfterStop = allowClose = false;
    log->clear(); busy = true;
    const QString host = frondInstallerRunner::conduitHostPath();
    QProcessEnvironment environment(QProcessEnvironment::InheritFromParent);
    if (!host.isEmpty() && qEnvironmentVariableIsEmpty("FROND_PALM_CONDUIT_HOST")) {
        environment = QProcessEnvironment::systemEnvironment();
        environment.insert(QStringLiteral("FROND_PALM_CONDUIT_HOST"), host);
    }
    const bool launched = client.start(coreFor(startDevice), arguments, environment);
    if (!launched) { busy = false; sessionLock.reset(); }
    else { attachInfrared(); attachSerial(); attachBluetooth(); }
    refresh(); notify(launched ? tr("Starting the device…") : tr("Could not start the device."));
}
QString MainWindow::bluetoothChoice() const {
    const auto mode = bluetooth->currentData().toString();
    return mode == "socket" ? "socket:" + bluetoothSocket->text() : mode;
}
bool MainWindow::bluetoothViaHub() const {
    const auto choice = bluetoothChoice();
    return choice == "radio" || choice == "phone" || (choice.startsWith("link:") && choice != "link:local" && frondLink::knownLink(choice));
}
// The core's endpoint: the socket path, or the hub's socket for this window.
QString MainWindow::bluetoothArgument() const {
    const auto choice = bluetoothChoice();
    if (choice.startsWith("socket:")) return choice.size() > 7 ? choice.mid(7) : QStringLiteral("off");
    if (!bluetoothViaHub()) return QStringLiteral("off");
    const auto path = frondLink::coreSocketPath("bt", QString::number(QCoreApplication::applicationPid()));
    return path.isEmpty() ? QStringLiteral("off") : path;
}
void MainWindow::loadBluetoothSettings() {
    const auto& value = runningPreferences.bluetooth;
    const QSignalBlocker blocked(bluetooth);
    frondLink::addConnectionChoices(bluetooth, value, false);
    bluetooth->setCurrentIndex(std::max(0, bluetooth->findData(value.startsWith("socket:") ? QString("socket") : value)));
    if (value.startsWith("socket:")) bluetoothSocket->setText(value.mid(7));
}
void MainWindow::showBluetooth(const QString& state) {
    // Through the hub its status shows instead of the socket.
    if (!state.isEmpty() && state != "off" && bluetoothViaHub() && bluetoothCore == bluetoothArgument()) {
        bluetoothState->setText(bluetoothLinkText); refresh(); return;
    }
    bluetoothState->setText(state.isEmpty() || state=="off" ? QString() : tr("Bluetooth: %1").arg(state));
}
void MainWindow::attachBluetooth() {
    const bool wanted = client.running() && frondFirmware::capabilities(runningDevice).bluetooth && bluetoothViaHub() &&
                        !bluetoothArgument().startsWith("off");
    if (!wanted) {
        link.setSticky("bt", {}); bluetoothAttach = {}; bluetoothListening = false;
        if (!bluetoothChoice().startsWith("link:")) bluetoothLinkText.clear();
        return;
    }
    const auto choice = bluetoothChoice();
    QJsonObject op{{"op", "bt-attach"}, {"machine", QFileInfo(sessionPath).completeBaseName()},
                         {"device", frondFirmware::deviceName(runningDevice)},
                         {"link", choice == "radio" || choice == "phone" ? QStringLiteral("radio") : choice.mid(5)},
                         {"socket", bluetoothArgument()}};
    // The phone is a second device on this Frond's radio, which the hub runs beside it.
    if (choice == "phone") op["phone"] = true;
    // With a Sync Manager profile assigned the phone gets a radio private to this machine and syncs to it.
    if (choice == "phone" && !syncMachineId.isEmpty()) {
        frondSync::SyncLibrary library;
        QString error;
        if (frondDesktopSync::openLibrary(library, error) &&
            library.FindAssignment(frondSync::MachineDeviceKey(syncMachineId.toStdString()))) {
            op["syncFolder"] = QString::fromStdString(std::string(library.Root()));
            op["syncMachine"] = syncMachineId;
        }
    }
    if (op == bluetoothAttach) return;
    bluetoothAttach = op;
    bluetoothListening = false;
    bluetoothLinkText = choice == "radio"   ? tr("Bluetooth: This Frond's radio")
                        : choice == "phone" ? tr("Bluetooth: %1, with the mobile phone").arg(phoneRadioName())
                                            : tr("Bluetooth: connecting to %1").arg(frondLink::connectionName(choice.mid(5)));
    link.setSticky("bt", op);
    if (bluetoothCore == bluetoothArgument()) bluetoothState->setText(bluetoothLinkText);
    refresh();
}
// Points the core at the hub's socket once the hub listens there and the core is free.
void MainWindow::applyBluetoothLink() {
    if (!client.running() || stopping || !bluetoothViaHub() || !bluetoothListening || !bluetoothSent.isEmpty()) return;
    const auto argument = bluetoothArgument();
    if (argument == bluetoothCore || !client.available()) return;
    if (send("bluetooth-mode", argument)) bluetoothSent = argument;
}
// A machine with a Sync Manager profile gets a radio of its own for the phone; others share the app's.
QString MainWindow::phoneRadioName() const {
    return bluetoothAttach.contains("syncMachine") ? tr("This machine's own radio") : tr("This Frond's radio");
}
void MainWindow::showBluetoothLink(const QJsonObject& s) {
    const auto peer = s.value("peer").toString(), state = s.value("state").toString();
    QString text;
    if (!s.value("listening").toBool()) text = tr("Bluetooth: couldn't make the controller socket");
    else if (state == "radio" && bluetoothChoice() == "phone") {
        // The phone's call: idle, dialling or online SPEED, once the phone has said.
        const auto call = s.value("call").toString().split(' ');
        const auto radioName = phoneRadioName();
        text = call[0] == "online" && call.size() > 1 ? tr("Bluetooth: %1, Mobile phone: online at %2").arg(radioName, call[1])
               : call[0] == "dialling" ? tr("Bluetooth: %1, Mobile phone: dialling").arg(radioName)
               : call[0] == "idle" ? tr("Bluetooth: %1, Mobile phone: idle").arg(radioName)
                                    : tr("Bluetooth: %1, with the mobile phone").arg(radioName);
    }
    else if (state == "radio") text = tr("Bluetooth: This Frond's radio");
    else if (state == "noradio") text = tr("Bluetooth: this Frond has no radio (btvirt is missing)");
    else if (state == "nophone") text = tr("Bluetooth: this Frond has no mobile phone (bluetooth-phone is missing)");
    else if (state == "here") text = tr("Bluetooth: this Frond's radio, with %1").arg(peer);
    else if (state == "there") text = tr("Bluetooth: %1's radio").arg(peer);
    else if (state == "notfound") text = tr("Bluetooth: %1 not found").arg(peer);
    else if (state == "keychanged") text = tr("Bluetooth: %1 key changed, pair again").arg(peer);
    else if (state == "forgotten") text = tr("Bluetooth: pair again with %1").arg(peer);
    else if (state == "unknown") text = tr("Bluetooth: Unknown connection");
    else text = tr("Bluetooth: connecting to %1").arg(peer);
    bluetoothLinkText = text;
    const bool listening = s.value("listening").toBool();
    if (listening && !bluetoothListening) { bluetoothListening = true; applyBluetoothLink(); }
    if (client.running() && bluetoothViaHub()) { bluetoothState->setText(text); refresh(); }
}
QString MainWindow::irdaChoice() const {
    return irda->currentData()=="tcp" ? "tcp:"+QString::number(irdaPort->value()) : irda->currentData().toString();
}
// A connection runs the core's IR on a Unix socket the hub joins to the link; one per window.
QString MainWindow::irdaArgument() const {
    const auto choice = irdaChoice();
    if (!choice.startsWith("link:")) return choice;
    if (!frondLink::knownLink(choice)) return QStringLiteral("off");
    const auto path = frondLink::coreSocketPath("ir", QString::number(QCoreApplication::applicationPid()));
    return path.isEmpty() ? QStringLiteral("off") : "unix:" + path;
}
// Leaving printer mode throws away output that is still held or arriving.
bool MainWindow::leavePrinterOk() {
    if (runningPreferences.infrared != "printer" || irdaChoice() == "printer") return true;
    const auto& s = irPrint.status;
    const bool unsaved = !irPrint.held.isEmpty() || (s.valid && (s.bytes > 0 || s.receiving > 0 || s.state == "receiving"));
    if (!unsaved) return true;
    return QMessageBox::question(this, tr("Discard the print?"),
                                 tr("The infrared printer has output you haven't saved or printed. Changing the choice discards it."),
                                 QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Discard;
}
void MainWindow::loadIrdaSettings() {
    const auto& value = runningPreferences.infrared;
    const QSignalBlocker blocked(irda);
    frondLink::setPhoneChoice(irda, frondFirmware::capabilities(runningDevice).irPhone);
    frondLink::addConnectionChoices(irda, value);
    irda->setCurrentIndex(std::max(0, irda->findData(value.startsWith("tcp:") ? QString("tcp") : value)));
    irdaPort->setValue(value.startsWith("tcp:") ? value.mid(4).toInt() : 5030);
}
void MainWindow::refreshIrdaChoices() {
    for (auto* combo : {irda, serial, bluetooth}) {
        const auto current = combo->currentData().toString();
        const QSignalBlocker blocked(combo);
        frondLink::addConnectionChoices(combo, current, combo != bluetooth);
        combo->setCurrentIndex(std::max(0, combo->findData(current)));
    }
}
void MainWindow::showIrda(const QString& state) {
    if(state.isEmpty()){irdaState->clear();return;}
    const auto parts=state.split(' ',Qt::SkipEmptyParts);
    const auto mode=parts.value(0).section(':',0,0);
    // On a connection the hub's status shows instead of the socket.
    if (mode == "unix" && irda->currentData().toString().startsWith("link:")) { irdaState->setText(irdaLinkText); refresh(); return; }
    irda->setCurrentIndex(std::max(0,irda->findData(mode)));
    if(mode=="tcp"){
        const auto port=parts.value(1).section(':',-1).toInt();if(port>0)irdaPort->setValue(port);
    }
    if (mode == "printer") { irdaState->setText(tr("Printer: ready")); refresh(); return; }
    // "sync idle|linked|open; SYNC-STATE": the IR HotSync PC.
    if (mode == "sync") {
        const auto phase = parts.value(1).section(';', 0, 0);
        irdaState->setText(phase == "idle" ? tr("Infrared: Sync Manager") : tr("Infrared: Sync Manager, linked"));
        refresh(); return;
    }
    if (mode == "phone") {
        const auto phase = parts.value(1);
        irdaState->setText(phase == "online" && parts.size() > 2 ? tr("Mobile phone: online at %1").arg(parts[2])
                           : phase == "dialling" ? tr("Mobile phone: dialling")
                           : phase == "linked" ? tr("Mobile phone: linked") : tr("Mobile phone: idle"));
        refresh(); return;
    }
    irdaState->setText(state=="off"?QString():tr("Infrared: %1").arg(state));refresh();
}
void MainWindow::attachInfrared() {
    const auto choice = irdaChoice();
    const bool wanted = client.running() && frondFirmware::capabilities(runningDevice).infrared &&
                        frondLink::knownLink(choice) && irdaArgument().startsWith("unix:");
    if (!wanted) { link.setSticky("ir", {}); if (!choice.startsWith("link:")) irdaLinkText.clear(); return; }
    irdaLinkText = tr("Infrared: connecting to %1").arg(frondLink::connectionName(choice.mid(5)));
    link.setSticky("ir", {{"op", "ir-attach"}, {"machine", QFileInfo(sessionPath).completeBaseName()},
                          {"device", frondFirmware::deviceName(runningDevice)}, {"link", choice.mid(5)},
                          {"socket", irdaArgument().mid(5)}});
    irdaState->setText(irdaLinkText);
    refresh();
}
void MainWindow::showIrdaLink(const QJsonObject& s) {
    const auto peer = s.value("peer").toString(), state = s.value("state").toString(), far = s.value("far").toString();
    const auto machine = s.value("machine").toString().isEmpty() ? s.value("device").toString() : s.value("machine").toString();
    QString text;
    if (state == "joined") text = far == "asleep" ? tr("Infrared: %1, device asleep").arg(peer) :
                                  far == "paused" ? tr("Infrared: %1, device paused").arg(peer) :
                                  tr("Infrared: %1, joined to %2").arg(peer, machine);
    else if (state == "waiting") text = tr("Infrared: waiting for a machine on %1").arg(peer);
    else if (state == "busy") text = tr("Infrared on %1 is in use by %2").arg(peer, s.value("busyBy").toString());
    else if (state == "notfound") text = tr("Infrared: %1 not found").arg(peer);
    else if (state == "keychanged") text = tr("Infrared: %1 key changed, pair again").arg(peer);
    else if (state == "forgotten") text = tr("Infrared: pair again with %1").arg(peer);
    else if (state == "unknown") text = tr("Infrared: Unknown connection");
    else text = tr("Infrared: connecting to %1").arg(peer);
    irdaLinkText = text;
    if (client.running() && irda->currentData().toString().startsWith("link:")) { irdaState->setText(text); refresh(); }
}
void MainWindow::showConnections() {
    if (!connectionsWindow) connectionsWindow = new ConnectionsWindow(&link, this);
    connectionsWindow->show();
    connectionsWindow->raise();
    connectionsWindow->activateWindow();
}

void MainWindow::showControls() {
    if (!client.running()) return;
    const auto& profile = frondFirmware::profile(runningDevice);
    if (!controlsShown(profile)) return;
    ControlsDialog dialog(profile, controllerMapFor(runningPreferences, profile), this);
    connect(&dialog, &ControlsDialog::changed, this, [this](const ControllerMap& map, bool defaults) {
        auto prefs = runningPreferences;
        prefs.controllerMapSet = !defaults;
        prefs.controllerMap = defaults ? QString() : QString::fromStdString(map.encode());
        if (const auto error = frondSessions::writePreferences(sessionPath, prefs); !error.isEmpty()) return failure(error);
        runningPreferences = prefs;
        controllerMapUnsent = QString::fromStdString(map.encode());
        if (!stopping && client.available() && send("controller-map", controllerMapUnsent)) controllerMapUnsent.clear();
    });
    dialog.exec();
}
void MainWindow::showSyncManager() {
    if (!syncWindow) syncWindow = new SyncWindow(this);
    syncWindow->machineNames.clear();
    for (int i = 0; i < sessionList->count(); ++i) {
        const auto path = sessionList->item(i)->data(Qt::UserRole).toString();
        const auto id = frondDesktopSync::readMachineId(path);
        if (!id.isEmpty())
            syncWindow->machineNames.insert(QString::fromStdString(frondSync::MachineDeviceKey(id.toStdString())),
                                            QFileInfo(path).completeBaseName());
    }
    // Opened during a session: only what applies to that device's kind.
    const auto protocol = client.running() ? frondDesktopSync::protocol(runningDevice) : frondDesktopSync::Protocol::none;
    syncWindow->setDeviceKind(protocol == frondDesktopSync::Protocol::hotSync      ? "palm"
                              : protocol == frondDesktopSync::Protocol::activeSync ? "winmo"
                              : protocol == frondDesktopSync::Protocol::psion      ? "psion"
                                                                                   : "");
    syncWindow->show();
    syncWindow->refresh();
    syncWindow->raise();
    syncWindow->activateWindow();
}

QString MainWindow::modemSyncArgument() {
    if (syncMachineId.isEmpty()) return "pty";
    frondSync::SyncLibrary library;
    QString error;
    if (!frondDesktopSync::openLibrary(library, error)) return "pty";
    return library.FindAssignment(frondSync::MachineDeviceKey(syncMachineId.toStdString())) ? "sync" : "pty";
}

bool MainWindow::editSyncSettings(const QString& session, QWidget* parent) {
    QString error;
    const auto id = client.running() ? syncMachineId : frondDesktopSync::machineId(session, error);
    if (id.isEmpty()) {
        QMessageBox::warning(parent, tr("Sync settings"), error.isEmpty() ? syncMachineError : error);
        return false;
    }
    const auto device = client.running() ? runningDevice : frondFirmware::deviceFromId(infoFor(session).device);
    if (!frondDesktopSync::editMachine(parent, id, frondDesktopSync::protocol(device),
                                       frondDesktopSync::cradleHotSync(device) &&
                                           deviceProfileNetworkHotSync5(frondFirmware::profile(device)))) return false;
    if (syncWindow) syncWindow->refresh();
    if (client.available() && frondFirmware::capabilities(runningDevice).modem && frondFirmware::runs68k(runningDevice)) send("modem-sync", modemSyncArgument());
    if (client.running()) attachBluetooth();
    return true;
}

void MainWindow::startSync() {
    if (!client.available() || busy || stopping || syncRunning || exchangeStage != ExchangeStage::None ||
        !frondDesktopSync::startsFromBar(runningDevice)) return;
    if (syncMachineId.isEmpty()) return failure(syncMachineError);
    frondSync::SyncLibrary library;
    QString error;
    if (!frondDesktopSync::openLibrary(library, error)) return failure(error);
    const auto key = frondSync::MachineDeviceKey(syncMachineId.toStdString());
    auto assignment = library.FindAssignment(key);
    if (!assignment) {
        const auto startedSession = sessionPath;
        if (!editSyncSettings(startedSession, this)) return;
        if (!client.available() || busy || stopping || sessionPath != startedSession) return;
        assignment = library.FindAssignment(key);
        if (!assignment) return;
    }
    if (frondDesktopSync::protocol(runningDevice) == frondDesktopSync::Protocol::activeSync) {
        send("activesync-start", "ask");
        return;
    }
    if (frondDesktopSync::protocol(runningDevice) == frondDesktopSync::Protocol::psion) {
        send("psion-sync");
        return;
    }
    QString connection;
    if (deviceProfileNetworkHotSync5(frondFirmware::profile(runningDevice))) {
        const auto selected = library.FindProfile(assignment->profileId);
        frondSync::SyncProfile profile;
        std::string problem;
        if (!selected) return failure(tr("This profile is unavailable."));
        if (!profile.Open(library.ProfilePath(*selected), problem)) return failure(QString::fromStdString(problem));
        connection = profile.HotSyncUsesNetwork(key) ? "network" : "local";
    }
    send("sync-start", connection);
}

void MainWindow::showSyncStatus(const QString& state) {
    const bool wasRunning = syncRunning;
    syncRunning = state.startsWith("syncing ");
    if (wasRunning != syncRunning) refresh();
    const bool active = frondDesktopSync::protocol(runningDevice) == frondDesktopSync::Protocol::activeSync;
    const bool psion = frondDesktopSync::protocol(runningDevice) == frondDesktopSync::Protocol::psion;
    const auto label = active ? tr("ActiveSync") : psion ? tr("Sync") : tr("HotSync");
    const bool question = active && syncRunning && state.section(' ', 2, 2) == "partnership-question";
    askPartnership(question);
    if (question) notify(tr("ActiveSync: waiting for an answer"), 0);
    else if (syncRunning) notify(tr("%1: %2").arg(label, state.mid(8)), 0);
    else if (state.startsWith("done ") || state.startsWith("failed ")) {
        const bool failed = state.startsWith("failed ");
        const auto details = state.section(": ", 1);
        notify(failed ? tr("%1 failed: %2").arg(label, details) : tr("%1 complete: %2").arg(label, details), 10000);
        log->appendPlainText(tr("%1: %2").arg(label, state));
        if (!failed && panels->current() == 0) { appsStale = true; listApps(); }
        if (syncWindow && !QApplication::activeModalWidget()) syncWindow->refresh();
    } else if (state == "off" && wasRunning) notify({}, 0);
}

// Opened without a nested event loop, like failure(). Closing it (Esc) connects as a guest, as
// cancelling desktop ActiveSync's setup did.
void MainWindow::askPartnership(bool open) {
    if (!open) {
        partnershipUnsent.clear();
        partnershipAnswered = false;
        if (auto* box = partnershipBox.data()) {
            partnershipBox = nullptr;
            box->close();
        }
        return;
    }
    if (partnershipBox || partnershipAnswered) return;
    auto* box = new QMessageBox(QMessageBox::Question, tr("ActiveSync"), tr("Set up an ActiveSync partnership with this device?"),
                                QMessageBox::NoButton, this);
    box->setObjectName("partnershipQuestion");
    auto* setUp = box->addButton(tr("Set up"), QMessageBox::AcceptRole);
    auto* guest = box->addButton(tr("Connect as guest"), QMessageBox::RejectRole);
    setUp->setObjectName("partnershipSetUp");
    guest->setObjectName("partnershipGuest");
    box->setDefaultButton(setUp);
    box->setEscapeButton(guest);
    connect(box, &QDialog::finished, box, &QObject::deleteLater);
    connect(box, &QDialog::finished, this, [this, box, setUp] {
        if (partnershipBox != box) return;
        partnershipBox = nullptr;
        partnershipAnswered = true;
        partnershipUnsent = box->clickedButton() == setUp ? "set-up" : "guest";
        sendPartnershipAnswer();
    });
    partnershipBox = box;
    box->open();
}
void MainWindow::sendPartnershipAnswer() {
    if (partnershipUnsent.isEmpty() || !client.running() || stopping || !client.available()) return;
    if (client.requestBackground("activesync-answer", partnershipUnsent)) partnershipUnsent.clear();
}

QString MainWindow::serialChoice() const {
    const auto mode = serial->currentData().toString();
    return mode == "tcp" ? "tcp:" + QString::number(serialPort->value()) : mode;
}
// A connection runs the core's serial port on a Unix socket the hub opens once the channel joins.
QString MainWindow::serialArgument() const {
    const auto choice = serialChoice();
    if (!choice.startsWith("link:")) return choice;
    if (!frondLink::knownLink(choice)) return QStringLiteral("off");
    const auto path = frondLink::coreSocketPath("serial", QString::number(QCoreApplication::applicationPid()));
    return path.isEmpty() ? QStringLiteral("off") : "unix:" + path;
}
void MainWindow::attachSerial() {
    const auto choice = serialChoice();
    const bool wanted = client.running() && frondFirmware::capabilities(runningDevice).serial &&
                        frondLink::knownLink(choice) && serialArgument().startsWith("unix:");
    if (!wanted) { link.setSticky("serial", {}); if (!choice.startsWith("link:")) serialLinkText.clear(); return; }
    serialLinkText = tr("Serial: connecting to %1").arg(frondLink::connectionName(choice.mid(5)));
    link.setSticky("serial", {{"op", "serial-attach"}, {"machine", QFileInfo(sessionPath).completeBaseName()},
                              {"device", frondFirmware::deviceName(runningDevice)}, {"link", choice.mid(5)},
                              {"socket", serialArgument().mid(5)}});
    serialState->setText(serialLinkText);
    refresh();
}
void MainWindow::showSerialLink(const QJsonObject& s) {
    const auto peer = s.value("peer").toString(), state = s.value("state").toString(), far = s.value("far").toString();
    const auto machine = s.value("machine").toString().isEmpty() ? s.value("device").toString() : s.value("machine").toString();
    QString text;
    if (state == "joined") text = far == "asleep" ? tr("Serial: %1, port closed").arg(peer) :
                                  far == "paused" ? tr("Serial: %1, device paused").arg(peer) :
                                  tr("Serial: %1, joined to %2").arg(peer, machine);
    else if (state == "waiting") text = tr("Serial: waiting for a machine on %1").arg(peer);
    else if (state == "busy") text = tr("Serial on %1 is in use by %2").arg(peer, s.value("busyBy").toString());
    else if (state == "notfound") text = tr("Serial: %1 not found").arg(peer);
    else if (state == "keychanged") text = tr("Serial: %1 key changed, pair again").arg(peer);
    else if (state == "forgotten") text = tr("Serial: pair again with %1").arg(peer);
    else if (state == "unknown") text = tr("Serial: Unknown connection");
    else text = tr("Serial: connecting to %1").arg(peer);
    serialLinkText = text;
    if (client.running() && serial->currentData().toString().startsWith("link:")) { serialState->setText(text); refresh(); }
}
// Live readout of the core's serial-state reply: "off", "off <error>" or
// "<pty|tcp> <endpoint> <connected|waiting>". Empty while no core is running.
// While running, the mode and port follow what the core actually has open.
void MainWindow::showSerial(const QString& state) {
    const auto parts = state.split(' ');
    // On a connection the hub's status shows instead of the socket.
    if (parts[0] == "unix" && serial->currentData().toString().startsWith("link:")) {
        serialState->setText(serialLinkText); refresh(); return;
    }
    if (!state.isEmpty()) {
        serial->setCurrentIndex(std::max(0, serial->findData(parts[0])));
        if (parts[0] == "tcp" && parts.size() > 1) {
            const auto port = parts[1].section(':', -1).toInt();
            if (port > 0) serialPort->setValue(port);
        }
        refresh();
    }
    if (state.isEmpty()) serialState->clear();
    else if (parts[0] == "off") serialState->setText(parts.size() > 1 ? tr("Serial: off, %1").arg(state.mid(4)) : QString());
    else if (parts[0] == "sync") serialState->setText(tr("Serial: Sync Manager"));
    else if (parts[0] == "keyboard") {
        // "keyboard ready|low-power|pulsing|asleep|idle" from the core's Palm Portable Keyboard.
        const auto phase = parts.value(1);
        serialState->setText(phase == "ready" ? tr("Keyboard: ready") : phase == "pulsing" ? tr("Keyboard: waking the driver")
                             : phase == "asleep" ? tr("Keyboard: no driver answered") : tr("Keyboard: low power"));
    }
    else if (parts[0] == "ppp") serialState->setText(parts.size() > 1 ? tr("Direct PPP: %1").arg(state.mid(4)) : tr("Direct PPP"));
    else if (parts[0] == "modem" && parts.size() > 1) {
        // "modem STATE [SPEED]; hotsync pty /dev/pts/N connected|waiting" with a HotSync link.
        const auto modem = state.section("; ", 0, 0).split(' ');
        const auto sync = state.section("; hotsync ", 1).split(' ');
        auto text = modem.value(1) == "online" && modem.size() > 2 ? tr("Modem: online at %1").arg(modem[2])
                    : modem.value(1) == "dialling" ? tr("Modem: dialling") : tr("Modem: idle");
        if (sync.size() > 1) text = tr("%1, HotSync on %2").arg(text, sync[1]);
        serialState->setText(text);
    }
    else if (parts.size() == 3)
        serialState->setText(tr("Serial: %1, %2").arg(parts[1], parts[2] == "connected" ? tr("connected") : tr("waiting for a connection")));
    else serialState->setText(tr("Serial: %1").arg(state));
}
void MainWindow::loadSerialSettings() {
    const auto& value = runningPreferences.serial;
    const QSignalBlocker blocked(serial);
    frondLink::setModemChoice(serial, frondFirmware::capabilities(runningDevice).modem);
    frondLink::setPppChoice(serial, frondFirmware::directPpp(runningDevice) && frondFirmware::capabilities(runningDevice).serial);
    frondLink::setKeyboardChoice(serial, frondFirmware::runs68k(runningDevice) && frondFirmware::capabilities(runningDevice).serial,
                                 frondFirmware::serialKeyboard(runningDevice));
    frondLink::addConnectionChoices(serial, value);
    serial->setCurrentIndex(std::max(0, serial->findData(value.startsWith("tcp:") ? QString("tcp") : value)));
    serialPort->setValue(value.startsWith("tcp:") ? value.mid(4).toInt() : 5023);
}
QString MainWindow::usbArgument() const {
    const auto mode = usb->currentData().toString();
    return mode == "tcp" ? "tcp:" + QString::number(usbPort->value()) : mode;
}
// The core's usb-state reply: "off", "off <error>", "<pty|tcp> <endpoint> <connected|waiting> <bus phase>"
// or, for a network link, "on <bus phase>[ rndis up| rndis starting]".
void MainWindow::showUsb(const QString& state) {
    const auto parts = state.split(' ');
    zaurusUsbCableAttached = !state.isEmpty() && frondFirmware::isZaurus(runningDevice) && parts[0] != "off";
    if (!state.isEmpty()) {
        usb->setCurrentIndex(std::max(0, usb->findData(parts[0])));
        if (parts[0] == "tcp" && parts.size() > 1) {
            const auto port = parts[1].section(':', -1).toInt();
            if (port > 0) usbPort->setValue(port);
        }
    }
    if (state.isEmpty()) usbState->clear();
    else if (parts[0] == "off") usbState->setText(parts.size() > 1 ? tr("USB: off, %1").arg(state.mid(4)) : QString());
    else if (parts[0] == "sync") usbState->setText(tr("USB: Sync Manager"));
    else if (zaurusUsbCableAttached)
        usbState->setText(parts.value(1) == "running" ? tr("USB: %1 enumerated").arg(deviceLabel()) : tr("USB: cable in"));
    else if (parts[0] == "on")
        usbState->setText(state.endsWith(" rndis up") ? tr("USB: network up") : parts.size() > 1 && parts[1] == "running"
                          ? tr("USB: %1 enumerated").arg(deviceLabel()) : tr("USB: cable in"));
    else if (parts.size() == 4)
        usbState->setText(tr("USB: %1, %2, %3").arg(parts[1], parts[2] == "connected" ? tr("connected") : tr("waiting for a connection"),
                                                    parts[3] == "running" ? tr("%1 enumerated").arg(deviceLabel()) : tr("%1 %2").arg(deviceLabel(), parts[3])));
    else usbState->setText(tr("USB: %1").arg(state));
    if (!state.isEmpty()) refresh();
}
void MainWindow::loadUsbSettings() {
    const auto value = frondFirmware::isZaurus(runningDevice) ? QStringLiteral("off") : runningPreferences.usb;
    usb->setCurrentIndex(std::max(0, usb->findData(value.startsWith("tcp:") ? QString("tcp") : value)));
    usbPort->setValue(value.startsWith("tcp:") ? value.mid(4).toInt() : 5024);
    for (auto* source : {&usbPrint, &irPrint}) { source->held.clear(); source->status = {}; source->stage = PrinterStage::None; source->dir.reset(); }
    irPrint.panel->hideReceived();
    usbPortStart = usbPortResync = false;
    printerPanel->setPort(runningPreferences.usbPort);
    moduleStartSent = moduleStartPending = false;
    printerPanel->setModuleOn(runningPreferences.wifiModule);
    printerPanel->setModuleReadout({});
    printerPanel->setReadout(false, 0);
    printerPanel->hideReceived();
}
void MainWindow::printerPoll() {
    if (!client.running() || stopping || busy || irdaQueued || !client.available()) return;
    const auto caps = frondFirmware::capabilities(runningDevice);
    const auto port = printerPanel->port();
    // One request at a time: every source that's wanted takes a turn of the poll, the Dana Wireless's
    // module, the USB Wi-Fi adapter or printer and the IR printer.
    enum class Poll { Module, UsbWifi, UsbPrinter, IrPrinter };
    QList<Poll> wanted;
    if (caps.builtInWifi && moduleStartSent) wanted << Poll::Module;
    if (port == "wifi" && caps.usbWifi) wanted << Poll::UsbWifi;
    if (port == "printer" && caps.usbPrinter) wanted << Poll::UsbPrinter;
    if (runningPreferences.infrared == "printer" && caps.infrared) wanted << Poll::IrPrinter;
    if (wanted.isEmpty()) return;
    switch (wanted[pollTurn++ % unsigned(wanted.size())]) {
        case Poll::Module: client.request("wifi-module-state"); break;
        case Poll::UsbWifi: client.request("usb-port-state"); break;
        case Poll::UsbPrinter: usbPrint.stage = PrinterStage::None; client.request("printer", "status"); break;
        case Poll::IrPrinter: irPrint.stage = PrinterStage::None; client.request("irprinter", "status"); break;
    }
}
// The reply to usb-port or usb-port-state. A switch has taken effect; a state reply updates the readout, and
// after a failed switch also shows which port the core kept.
void MainWindow::usbPortReply(bool switched, const QString& message) {
    const auto state = frondPrint::parseUsbPort(message);
    if (!state.valid) return;
    if (usbPortResync) {
        usbPortResync = false;
        runningPreferences.usbPort = state.port;
        printerPanel->setPort(state.port);
        savePeripherals();
    }
    if (state.port == "wifi" && printerPanel->port() == "wifi") printerPanel->setLinkReadout(frondPrint::wifiReadout(state));
    if (switched && !stopping) notify(tr("Running. Sessions save automatically on close."));
}
frond::PrintText MainWindow::printerText(const PrintSource& src) const {
    return frond::renderPrintText(reinterpret_cast<const uint8_t*>(src.held.constData()), size_t(src.held.size()));
}
void MainWindow::printerShow(PrintSource& src) {
    const qint64 total = src.held.size() + (src.status.valid ? src.status.bytes : 0);
    if (&src == &irPrint) {
        if (irdaChoice() == "printer")
            irdaState->setText(total > 0 ? tr("Printer: %n byte(s) received", nullptr, int(total)) : tr("Printer: ready"));
    } else if (src.panel->plugged()) src.panel->setReadout(src.status.attached, total);
    // Say which printer a job came from only when the Dana has both.
    const bool both = frondFirmware::capabilities(runningDevice).usbPrinter && irdaChoice() == "printer";
    src.panel->setSource(!both ? QString() : &src == &irPrint ? tr("infrared printer") : tr("USB printer"));
    if (src.held.isEmpty()) src.panel->hideReceived();
    else src.panel->showReceived(src.held.size(), printerText(src).renderable);
}
// The held job also lives in src.dir/held.raw, which Save raw publishes from; it goes with the
// held bytes, and with src.dir when the machine stops or the app exits.
void MainWindow::printerClearHeld(PrintSource& src) {
    src.held.clear();
    if (src.dir) QFile::remove(src.dir->filePath("held.raw"));
    printerShow(src);
}
// Takes the job out of the core into a private temp file, reads it and deletes the file.
void MainWindow::printerCollect(PrintSource& src) {
    if (!src.dir) src.dir = std::make_unique<QTemporaryDir>();
    if (!src.dir->isValid()) { failure(tr("Couldn't make a folder for the print.")); return; }
    src.stage = PrinterStage::Collect;
    if (!send(src.command, "save " + src.dir->filePath("job.raw"))) src.stage = PrinterStage::None;
}
// Returns true when this was the reply that ends the start-up checks.
bool MainWindow::printerResult(PrintSource& src, bool ok, const QString& message) {
    const auto stage = std::exchange(src.stage, PrinterStage::None);
    const auto status = frondPrint::parseStatus(message);
    if (status.valid) src.status = status;
    if (stage == PrinterStage::Collect) {
        const auto path = src.dir ? src.dir->filePath("job.raw") : QString();
        QByteArray bytes;
        QFile file(path);
        const bool read = ok && !path.isEmpty() && file.open(QIODevice::ReadOnly);
        if (read) bytes = file.readAll();
        file.close();
        if (!path.isEmpty()) QFile::remove(path);
        bool kept = read;
        if (read) {
            QFile held(src.dir->filePath("held.raw"));
            kept = held.open(QIODevice::WriteOnly | QIODevice::Append) && held.write(bytes) == bytes.size();
            if (kept) held.close();
            else { held.close(); QFile::remove(held.fileName()); }
        }
        if (kept) src.held += bytes;
        else if (read) failure(tr("The print couldn't be kept in the temporary folder."));
        else {
            const auto text = status.error.isEmpty() ? message : status.error;
            failure(status.valid && (status.last == "rejected" || status.last == "uncertain")
                        ? tr("The print couldn't be saved (%1): %2").arg(status.last, text)
                        : tr("The print couldn't be saved: %1").arg(text));
        }
    } else if (stage == PrinterStage::Attach || stage == PrinterStage::Chain) {
        if (!ok) {
            failure(message);
            usbPortResync = true;
            send("usb-port-state");
        }
    } else if (!ok) {
        if (stage == PrinterStage::Discard) failure(message);
        return false;
    }
    printerShow(src);
    if (stage == PrinterStage::None && !stopping && frondPrint::received(status)) printerCollect(src);
    return stage == PrinterStage::Chain;
}
void MainWindow::printerSavePdf(PrintSource& src) {
    const auto path = outputFile(tr("Save as PDF"), tr("PDF files (*.pdf)"), "Print.pdf");
    if (path.isEmpty()) return;
    QPrinter printer(QPrinter::HighResolution);
    frondPrint::pdfOutput(&printer, path);
    if (frondPrint::drawPages(&printer, printerText(src)) == 0) { failure(tr("Couldn't write %1.").arg(path)); return; }
    printerClearHeld(src);
    notify(tr("Saved %1.").arg(path));
}
void MainWindow::printerPrint(PrintSource& src) {
    QPrinter printer(QPrinter::HighResolution);
    QPrintDialog dialog(&printer, this);
    if (dialog.exec() != QDialog::Accepted) return;
    if (frondPrint::drawPages(&printer, printerText(src)) == 0) { failure(tr("Couldn't print.")); return; }
    printerClearHeld(src);
    notify(tr("Sent to the printer."));
}
void MainWindow::printerSaveRaw(PrintSource& src) {
    // The dialog has already asked about replacing an existing file.
    const auto path = QFileDialog::getSaveFileName(this, tr("Save raw file"), QDir::homePath() + "/Print.raw");
    if (path.isEmpty()) return;
    // QSaveFile writes a temporary file in the target folder and renames it over the target on
    // commit, so a failed or interrupted save leaves no partial file.
    QFile source(src.dir ? src.dir->filePath("held.raw") : QString());
    QSaveFile file(path);
    bool done = source.open(QIODevice::ReadOnly) && file.open(QIODevice::WriteOnly);
    while (done && !source.atEnd()) {
        const auto chunk = source.read(1 << 16);
        done = !chunk.isEmpty() && file.write(chunk) == chunk.size();
    }
    if (!done || !file.commit()) {
        file.cancelWriting();
        failure(tr("Couldn't write %1.").arg(path));
        return;
    }
    printerClearHeld(src);
    notify(tr("Saved %1.").arg(path));
}
QString MainWindow::outputFile(const QString& title, const QString& filter, const QString& defaultName) {
    QFileDialog dialog(this, title, QDir::homePath() + '/' + defaultName, filter);
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix(filter.contains("*.frondms") ? "frondms" : filter.contains("*.frondsd") ? "frondsd" : filter.contains("*.frond") ? "frond" : filter.contains("*.img") ? "img" : "zip");
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty()) return {};
    return QFileInfo(dialog.selectedFiles().first()).absoluteFilePath();
}
void MainWindow::save(bool saveAs) {
    if (!client.available() || (stopping && !zaurusRemoteKey.isEmpty())) return;
    if (stopping && danaView.finishChanges()) return;
    if (!saveAs) {
        savingPath = sessionPath; send("save", sessionPath);
        return;
    }
    if (frondFirmware::isZaurus(runningDevice)) return;
    const auto path = outputFile(tr("Save a Copy"), tr("Frond sessions (*.frond)"), deviceLabel() + ".frond");
    if (path.isEmpty()) return;
    saveCopyTo(path);
}
void MainWindow::saveCopyTo(const QString& path) {
    if (!client.available() || frondFirmware::isZaurus(runningDevice)) return;
    if (frondFirmware::linkedCards(runningDevice)) {
        const bool two = deviceProfileCardSlotCount5(frondFirmware::profile(runningDevice)) > 1;
        const bool stick = deviceProfileLinkedStick5(frondFirmware::profile(runningDevice));
        for (const auto* slot : {stick ? "ms-state" : "sd-state", "sd2-state"}) {
            if (!two && QLatin1String(slot) == QLatin1String("sd2-state")) break;
            const auto result=frondDanaCards::request(client,slot);
            if (!result.ok) return failure(result.message);
            const auto state=frondDanaCards::state(result.message);
            if (!state.known) return failure(two ? tr("Couldn't read both card slots.") : tr("Couldn't read the card slot."));
            if (state.present) return failure(stick ? tr("Take the Memory Stick out, then save a copy.") :
                                              two ? tr("Use Export portable folder to copy this machine with its cards.") :
                                                    tr("Use Export portable folder to copy this machine with its card."));
        }
    }
    const auto dest = frondSessions::exportDestDir(path);
    if (QFileInfo(dest).canonicalFilePath() == QFileInfo(frondSessions::machineDirOf(sessionPath)).canonicalFilePath() &&
        QFileInfo(dest).exists())
        return failure(tr("That is the session itself."));
    if (!confirmReplace(dest)) return;
    const auto name = QFileInfo(dest).fileName();
    const auto destFrond = dest + '/' + name + ".frond";
    copyLock = std::make_unique<QLockFile>(destFrond + ".lock"); copyLock->setStaleLockTime(0);
    if (frondSessions::isMachineFolder(dest) && !frondSessions::tryLockSession(*copyLock, destFrond)) { copyLock.reset(); return failure(tr("This session is open in another Frond.")); }
    // The core saves the copy into a staging folder; the working session's files stay as they are.
    copyStaging = frondSessions::makeStaging(dest);
    if (copyStaging.isEmpty() || !QDir().mkdir(copyStaging + '/' + name)) {
        frondSessions::removeStaging(copyStaging); copyStaging.clear(); copyLock.reset();
        return failure(tr("Couldn't save the session."));
    }
    pendingCopy = dest;
    savingPath = copyStaging + '/' + name + '/' + name + ".frond";
    if (!send("save", savingPath)) {
        frondSessions::removeStaging(copyStaging); copyStaging.clear(); pendingCopy.clear(); savingPath.clear(); copyLock.reset();
    }
}
// False when `dest` can't be written, or is a session the user doesn't want replaced.
bool MainWindow::confirmReplace(const QString& dest) {
    bool existing = false;
    if (const auto error = frondSessions::exportTargetError(dest, &existing); !error.isEmpty()) {
        failure(error);
        return false;
    }
    if (!existing) return true;
    return QMessageBox::question(this, tr("Replace"), tr("Replace the session %1?").arg(QFileInfo(dest).fileName()),
                                 QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes;
}
// Asks the core for the RAM databases when the Applications panel is open and the core is free.
void MainWindow::listApps() {
    if (!appsStale || panels->current() != 0 || !frondFirmware::palmOs(currentDevice()) || !frondFirmware::guestServices(currentDevice()) || !client.available() || busy || stopping || exchangeStage != ExchangeStage::None) return;
    appsStale = false;
    if (client.request("db-list")) { busy = true; refresh(); }
}
void MainWindow::databasesReply(bool ok, const QString& code, const QString& message) {
    const auto all = ok ? runningRules::parseDatabases(message) : std::vector<runningRules::Database>{};
    if (keyboardDriverCheck) {
        keyboardDriverCheck = false;
        if (ok && !runningRules::keyboardDriverInstalled(all))
            notify(tr("No keyboard driver in the device: install Palm's Universal Wireless Keyboard driver 1.13 and turn it on in Keyboard."), 15000);
        else notify(QString());
    }
    if (deleteApp.active && deleteApp.lookup) { deleteLookup(ok, message, all); return; }
    if (internalFiles) {
        // A failed list keeps the last one and says why; it isn't asked for again until the next change.
        internalFiles->setDatabases(ok ? all : knownDatabases);
        if (!ok) internalFiles->note->setText(message);
    }
    // A list isn't asked for on a sleeping Palm, which would wake it; the panel says it's asleep.
    if (!ok && code == "asleep") {
        knownDatabases.clear();
        appsPanel->setDatabases({}, tr("The device is asleep"));
        // A plain db-list never wakes it; ask again until the Palm is on, while the panel stays open.
        if (!appsRetryTimer) {
            appsRetryTimer = new QTimer(this);
            appsRetryTimer->setSingleShot(true);
            connect(appsRetryTimer, &QTimer::timeout, this, [this] { appsStale = true; listApps(); });
        }
        if (panels->current() == 0) appsRetryTimer->start(2000);
        return;
    }
    if (appsRetryTimer) appsRetryTimer->stop();
    // A list that can't be had (Palm OS still starting) is left as it was.
    if (!ok) { log->appendPlainText("db-list: " + message); return; }
    knownDatabases = all;
    appsPanel->setDatabases(all);
}
void MainWindow::openInternal() {
    if (!client.running()) return;
    if (internalFiles) { internalFiles->raise(); internalFiles->activateWindow(); return; }
    if (frondFirmware::isPsion(runningDevice)) { openPsionFiles(); return; }
    CardFilesWindow::Databases d;
    d.list = [this] { internalListWanted = true; listInternal(); };
    d.install = [this](const QStringList& files) {
        QList<QPair<QString, QString>> commands;
        for (const auto& f : files) commands << qMakePair(QStringLiteral("install"), f);
        startInternal("install", commands);
    };
    d.exportTo = [this](const QStringList& names, const QString& folder) {
        internalJob.temp = std::make_shared<QTemporaryDir>();
        QList<QPair<QString, QString>> commands;
        for (int i = 0; i < names.size(); ++i)
            commands << qMakePair(QStringLiteral("export-db"), internalJob.temp->filePath(QString::number(i) + ".zip") + "\n" + names[i]);
        startInternal("export", commands, folder);
    };
    d.remove = [this](const QStringList& names) {
        QList<QPair<QString, QString>> commands;
        for (const auto& n : names) commands << qMakePair(QStringLiteral("delete-db"), n);
        startInternal("delete", commands);
    };
    internalFiles = new CardFilesWindow(std::move(d), tr("Internal"), this);
    internalFiles->setObjectName("internalFilesWindow");
    internalFiles->deleteOnClose = true;
    connect(internalFiles, &QDialog::finished, this, [this] { refresh(); });
    internalFiles->show();
    refresh();
    // The window asked for the list while it was being built, before internalFiles was set.
    listInternal();
}
// Hexadecimal UTF-8, as the core's two-path file commands take each path.
static QString hexPath(const QString& path) { return QString::fromLatin1(path.toUtf8().toHex()); }

void MainWindow::openPsionFiles() {
    CardFilesWindow::Drive d;
    d.list = [this](const QString& path) { psionListPath = path; internalListWanted = true; listInternal(); };
    d.add = [this](const QStringList& files, const QString& folder) {
        QList<QPair<QString, QString>> commands;
        QStringList labels;
        for (const auto& f : files) {
            const auto name = QFileInfo(f).fileName();
            commands << qMakePair(QStringLiteral("psion-put"), hexPath(f) + '\n' + hexPath(frondCardFile::FatImage::joined(folder, name)));
            labels << name;
        }
        startInternal("add", commands, {}, labels);
    };
    d.exportTo = [this](const QStringList& paths, const QString& folder) {
        QList<QPair<QString, QString>> commands;
        QStringList labels;
        for (const auto& p : paths) {
            const auto name = p.section('/', -1);
            commands << qMakePair(QStringLiteral("psion-get"), hexPath(QDir(folder).filePath(name)) + '\n' + hexPath(p));
            labels << name;
        }
        startInternal("get", commands, folder, labels);
    };
    d.makeFolder = [this](const QString& path) {
        startInternal("mkdir", {qMakePair(QStringLiteral("psion-mkdir"), path)}, {}, {path.section('/', -1)});
    };
    d.remove = [this](const QStringList& paths) {
        QList<QPair<QString, QString>> commands;
        QStringList labels;
        for (const auto& p : paths) { commands << qMakePair(QStringLiteral("psion-delete"), p); labels << p.section('/', -1); }
        startInternal("delete", commands, {}, labels);
    };
    d.rename = [this](const QString& path, const QString& name) {
        startInternal("rename", {qMakePair(QStringLiteral("psion-rename"), hexPath(path) + '\n' + hexPath(name))}, {},
                      {path.section('/', -1)});
    };
    psionListPath = QStringLiteral("/");
    internalFiles = new CardFilesWindow(std::move(d), tr("C: drive"), this);
    internalFiles->setObjectName("internalFilesWindow");
    internalFiles->deleteOnClose = true;
    connect(internalFiles, &QDialog::finished, this, [this] { refresh(); });
    internalFiles->show();
    refresh();
    listInternal();
}
// psion-files: "space\tUSED\tTOTAL", then a line per entry, "d" or "f", its size and its hexadecimal name.
void MainWindow::psionFilesReply(bool ok, const QString& message) {
    if (!internalFiles || !internalFiles->remote()) return;
    if (!ok) { internalFiles->driveFailed(message); return; }
    std::vector<frondCardFile::Entry> entries;
    qint64 used = 0, total = 0;
    for (const auto& line : message.split('\n', Qt::SkipEmptyParts)) {
        const auto parts = line.split('\t');
        if (parts.size() != 3) continue;
        if (parts[0] == "space") { used = parts[1].toLongLong(); total = parts[2].toLongLong(); continue; }
        frondCardFile::Entry e;
        e.directory = parts[0] == "d";
        e.size = parts[1].toLongLong();
        e.name = QString::fromUtf8(QByteArray::fromHex(parts[2].toLatin1()));
        if (!e.name.isEmpty()) entries.push_back(e);
    }
    internalFiles->setDriveFiles(psionListPath, entries, used, total);
}
void MainWindow::psionBackup(bool restore) {
    if (!client.available() || busy || stopping || internalJob.active || !frondFirmware::isPsion(runningDevice)) return;
    const auto folder = QFileDialog::getExistingDirectory(this, restore ? tr("Restore C: from a backup folder") : tr("Back up C: to a folder"));
    if (folder.isEmpty()) return;
    if (restore && QMessageBox::question(this, tr("Restore"), tr("Replace the files on C: with the backup's?"),
                                         QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return;
    send(restore ? "psion-restore" : "psion-backup", folder);
}
// Asks for db-list for the Internal window (psion-files for a Psion's C: drive) once the core is free.
void MainWindow::listInternal() {
    if (!internalListWanted || !internalFiles || !client.available() || busy || stopping || internalJob.active ||
        exchangeStage != ExchangeStage::None || deleteApp.active || installTotal > 0)
        return;
    internalListWanted = false;
    if (!(internalFiles->remote() ? send("psion-files", psionListPath) : send("db-list"))) internalListWanted = true;
}
void MainWindow::startInternal(const QString& kind, const QList<QPair<QString, QString>>& commands, const QString& folder,
                               const QStringList& labels) {
    if (!client.available() || busy || stopping || internalJob.active || exchangeStage != ExchangeStage::None || deleteApp.active ||
        installTotal > 0) {
        if (internalFiles && internalFiles->remote()) internalFiles->driveDone(tr("Frond is busy. Try again in a moment."));
        else if (internalFiles) internalFiles->databasesDone(tr("Frond is busy. Try again in a moment."));
        return;
    }
    const auto temp = internalJob.temp;
    internalJob = {};
    internalJob.active = true;
    internalJob.kind = kind;
    internalJob.folder = folder;
    internalJob.queue = commands;
    internalJob.labels = labels;
    internalJob.temp = temp;
    internalNext();
}
void MainWindow::internalNext() {
    while (!internalJob.queue.isEmpty()) {
        const auto [command, argument] = internalJob.queue.takeFirst();
        internalJob.current = !internalJob.labels.isEmpty() ? internalJob.labels.takeFirst()
                            : command == "install" ? QFileInfo(argument).fileName() : argument.section('\n', -1);
        if (command == "export-db") internalJob.zips << argument.section('\n', 0, 0);
        if (send(command, argument)) return;
        if (command == "export-db") internalJob.zips.removeLast();
        internalJob.failed << internalJob.current + ": " + tr("Couldn't send it to the emulator.");
    }
    internalDone();
}
void MainWindow::internalReply(bool ok, const QString& message, bool cancelled) {
    if (cancelled) internalJob.queue.clear();
    if (ok) internalJob.done++;
    else {
        internalJob.failed << internalJob.current + ": " + message;
        if (internalJob.kind == "export") internalJob.zips.removeLast();
    }
    internalNext();
}
void MainWindow::internalDone() {
    auto job = internalJob;
    internalJob = {};
    appsStale = true;
    QString message;
    if (job.kind == "export") {
        int files = 0;
        for (const auto& zip : job.zips) {
            QString error;
            const int n = frondCardFiles::unzipInto(zip, job.folder, &error);
            if (n < 0) job.failed << error;
            else files += n;
        }
        message = files == 1 ? tr("1 file copied") : tr("%1 files copied").arg(files);
    } else if (job.kind == "install" || job.kind == "add") {
        message = tr("%1 added").arg(job.done);
    } else if (job.kind == "get") {
        message = job.done == 1 ? tr("1 file copied") : tr("%1 files copied").arg(job.done);
    } else if (job.kind == "mkdir" || job.kind == "rename") {
        message = QString();
    } else {
        message = job.done == 1 ? tr("1 deleted") : tr("%1 deleted").arg(job.done);
    }
    job.temp.reset();
    if (!job.failed.isEmpty())
        QMessageBox::warning(internalFiles ? static_cast<QWidget*>(internalFiles) : this,
                             job.kind == "install" || job.kind == "add" ? tr("Couldn't add the files")
                             : job.kind == "export" || job.kind == "get" ? tr("Couldn't copy to the folder")
                             : job.kind == "mkdir" ? tr("Couldn't make the folder")
                             : job.kind == "rename" ? tr("Couldn't rename") : tr("Couldn't delete"),
                             job.failed.join('\n'));
    if (internalFiles && internalFiles->remote()) internalFiles->driveDone(message);
    else if (internalFiles) internalFiles->databasesDone(message);
}
// Deletes an application and the RAM databases with its creator. The application goes first: if
// the core refuses it (ROM, running, open) nothing else is touched.
void MainWindow::deleteApplication(const QString& name) {
    if (!client.available() || busy || stopping || deleteApp.active) return;
    if (QMessageBox::question(this, tr("Delete"), tr("Delete %1 and its data?").arg(name),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
    deleteApp = {};
    deleteApp.active = deleteApp.lookup = true;
    deleteApp.name = name;
    if (!send("db-list", "wake")) deleteApp = {};
}
void MainWindow::deleteLookup(bool ok, const QString& message, const std::vector<runningRules::Database>& all) {
    if (!ok) { deleteApp = {}; failure(message); return; }
    const runningRules::Database* app = nullptr;
    for (const auto& d : all) if (d.name == deleteApp.name && d.application()) app = &d;
    if (!app) { deleteApp = {}; appsStale = true; failure(tr("There is no application named \"%1\".").arg(deleteApp.name)); return; }
    deleteApp.lookup = false;
    deleteApp.queue << app->name;
    for (const auto& d : runningRules::dataOf(all, *app)) deleteApp.queue << d.name;
    deleteApp.first = true;
    deleteNext();
}
void MainWindow::deleteNext() {
    if (deleteApp.queue.isEmpty()) {
        const auto name = deleteApp.name;
        const auto failed = deleteApp.failed;
        deleteApp = {};
        appsStale = true;
        if (failed.isEmpty()) notify(tr("Deleted %1.").arg(name));
        else failure(tr("%1 was deleted, but its data was not all: %2").arg(name, failed.join("; ")));
        return;
    }
    if (!send("delete-db", deleteApp.queue.takeFirst())) { deleteApp = {}; appsStale = true; }
}
void MainWindow::deleteReply(bool ok, const QString& message) {
    if (!ok && deleteApp.first) {
        deleteApp = {};
        appsStale = true;
        failure(message);
        return;
    }
    if (!ok) deleteApp.failed << message;
    deleteApp.first = false;
    deleteNext();
}
void MainWindow::exportDatabase(const QString& name) {
    const auto path = outputFile(tr("Export database"), tr("ZIP archives (*.zip)"), name + ".zip");
    if (!path.isEmpty()) send("export-db", path + "\n" + name);
}
// Any RAM database by name: launch it or export it.
void MainWindow::otherDatabase() {
    QDialog dialog(this);
    dialog.setObjectName("otherDialog");
    dialog.setWindowTitle(tr("Other database"));
    auto* layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(tr("Palm database name"), &dialog));
    auto* name = new QComboBox(&dialog);
    name->setObjectName("otherName");
    name->setEditable(true);
    for (const auto& d : knownDatabases) name->addItem(d.name);
    name->setCurrentIndex(-1);
    layout->addWidget(name);
    auto* buttons = new QDialogButtonBox(&dialog);
    auto* launchButton = buttons->addButton(tr("Launch"), QDialogButtonBox::AcceptRole);
    auto* exportButton = buttons->addButton(tr("Export…"), QDialogButtonBox::ActionRole);
    buttons->addButton(QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    launchButton->setObjectName("otherLaunch");
    exportButton->setObjectName("otherExport");
    QAbstractButton* chosen = nullptr;
    connect(buttons, &QDialogButtonBox::clicked, &dialog, [&](QAbstractButton* b) { chosen = b; if (b != buttons->button(QDialogButtonBox::Cancel)) dialog.accept(); else dialog.reject(); });
    if (dialog.exec() != QDialog::Accepted || name->currentText().trimmed().isEmpty()) return;
    const auto value = name->currentText().trimmed();
    if (chosen == launchButton) send("launch-app", value);
    else exportDatabase(value);
}
void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (installDropAllowed() && !installPaths(event->mimeData()).isEmpty()) event->acceptProposedAction();
}
void MainWindow::dropEvent(QDropEvent* event) {
    const auto paths = installPaths(event->mimeData());
    if (!installDropAllowed() || paths.isEmpty()) return;
    event->acceptProposedAction();
    installFiles(paths);
}
// Drops install on the same devices Ctrl+I does: Palm OS with guest services, Windows CE onto the SD card, or a Psion (.sis).
bool MainWindow::installDropAllowed() const {
    const auto device = currentDevice();
    return client.running() && ((frondFirmware::palmOs(device) && frondFirmware::guestServices(device)) ||
                                frondFirmware::installsToCard(device) || frondFirmware::isZaurus(device) ||
                                frondFirmware::isPsion(device));
}
// Palm databases, or any file for a device that installs onto its SD card.
QStringList MainWindow::installPaths(const QMimeData* data) const {
    const auto device = currentDevice();
    const bool anyFile = frondFirmware::installsToCard(device);
    const bool psion = frondFirmware::isPsion(device);
    const bool zaurus = frondFirmware::isZaurus(device);
    QStringList out;
    for (const auto& url : data->urls()) {
        const auto path = url.toLocalFile();
        const auto suffix = QFileInfo(path).suffix().toLower();
        if (path.isEmpty() || !QFileInfo(path).isFile()) continue;
        if (anyFile || (psion ? suffix == "sis" : zaurus ? suffix == "ipk" : suffix == "prc" || suffix == "pdb" || suffix == "pqa")) out << path;
    }
    return out;
}
void MainWindow::installFrondBench() {
    if (!benchDir) benchDir = std::make_unique<QTemporaryDir>();
    const auto path = benchDir->filePath("FrondBench.prc");
    if (!benchDir->isValid() || !saveFrondBench(path)) { failure(tr("Couldn't prepare FrondBench.")); return; }
    installFiles({path});
}
bool MainWindow::saveFrondBench(const QString& path) {
    QFile in(":/frondbench/FrondBench.prc");
    if (!in.open(QIODevice::ReadOnly)) return false;
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly)) return false;
    out.write(in.readAll());
    return out.commit();
}
bool MainWindow::canQueueZaurus(int slot) const {
    if (slot == compactFlashSlot) return zaurusCfKnown && zaurusCfPresent && !zaurusCfInserted &&
        zaurusCfProtectKnown && !zaurusCfProtect->isChecked();
    return sdKnown && cardPresent && !cardInserted && protectionKnown && !cardReadOnly->isChecked();
}

bool MainWindow::sendInstall(const QString& path) {
    if (!zaurusInstallSlot.isEmpty()) return send("zaurus-install", zaurusInstallSlot + ' ' + path);
    return send(frondFirmware::installsToCard(runningDevice) ? "install-copy" : "install", path);
}

void MainWindow::installFiles(const QStringList& paths) {
    if (paths.isEmpty() || busy || installTotal > 0) return;
    zaurusInstallSlot.clear();
    if (frondFirmware::isZaurus(runningDevice)) {
        const bool sd = canQueueZaurus(0), cf = canQueueZaurus(compactFlashSlot);
        if (!sd && !cf)
            return failure(tr("Unmount and eject a writable SD or external CF card before queuing packages."));
        if (sd && cf) {
            const QStringList names{tr("SD card"), tr("External CF")};
            bool chosen = false;
            const auto card = QInputDialog::getItem(this, tr("Queue IPK packages"), tr("Card"), names, 0, false, &chosen);
            if (!chosen) return;
            zaurusInstallSlot = card == names.first() ? "sd" : "cf";
        } else {
            zaurusInstallSlot = sd ? "sd" : "cf";
        }
    } else if (paths.size() == 1) {
        send("install", QFileInfo(paths.first()).absoluteFilePath());
        return;
    }
    installQueue.clear(); installFailed.clear(); installHint = 0;
    for (const auto& path : paths) installQueue << QFileInfo(path).absoluteFilePath();
    installTotal = installQueue.size();
    while (installTotal > 0 && !installNext()) {}
}
// Sends the next file; false when it couldn't be sent (counted as failed), true once one is in
// flight or the batch has ended.
bool MainWindow::installNext() {
    if (installQueue.isEmpty()) return true;
    installCurrent = installQueue.takeFirst();
    const int number = installTotal - installQueue.size();
    if (sendInstall(installCurrent)) {
        notify((zaurusInstallSlot.isEmpty() ? tr("Installing %1 of %2…") : tr("Queuing %1 of %2…"))
                   .arg(number).arg(installTotal));
        return true;
    }
    installFailed << QFileInfo(installCurrent).fileName() + ": " + tr("Couldn't send it to the emulator.");
    if (!installQueue.isEmpty()) return false;
    installTotal = 0;
    failure(installFailed.join('\n'));
    installFailed.clear();
    return true;
}
// Takes a batch install's reply. True when it is dealt with: more files follow, or the summary
// was shown. False lets the usual handling run (cancelled, or the window is closing).
bool MainWindow::installResult(bool ok, const QString& code, const QString& message) {
    if (!ok && (code == "cancelled" || stopping)) { installQueue.clear(); installTotal = 0; return false; }
    if (!ok) {
        installFailed << QFileInfo(installCurrent).fileName() + ": " + message;
        if (code == "not-ready") ++installHint;
    }
    while (!installQueue.isEmpty()) {
        if (installNext()) return true;
    }
    if (installTotal == 0) return true;
    const auto failed = installFailed;
    const int hint = installHint, total = installTotal;
    installTotal = 0; installFailed.clear(); installHint = 0;
    if (failed.isEmpty()) return false;
    if (!zaurusInstallSlot.isEmpty()) {
        notify(tr("Queued %1 of %2.").arg(total - failed.size()).arg(total));
        failure(failed.join('\n') + (total > failed.size()
            ? tr("\n\nInsert the card and open Add/Remove Software on the Zaurus.") : QString()));
        return true;
    }
    notify(tr("Installed %1 of %2.").arg(total - failed.size()).arg(total));
    failure(failed.join('\n') + (hint ? tr("\n\nWait for Palm OS to finish its current activity, then try again.") : QString()));
    return true;
}
// Goes in the background slot, so a switch between apps never holds up a command the user just gave.
void MainWindow::sendAppActive() {
    if (appActiveUnsent.isEmpty() || !client.running() || stopping || !client.available()) return;
    if (client.requestBackground("app-active", appActiveUnsent)) appActiveUnsent.clear();
}
bool MainWindow::send(const QString& command, const QString& argument) {
    if (!client.request(command, argument)) return false;
    busy = true; refresh(); notify(tr("Working…"));
    const bool msCard = command == "ms-create" || command == "ms-insert" || command == "ms-export";
    const bool cfCard = command == "cf-insert" || command == "cf-export";
    if (command == "sd-create" || command == "sd-insert" || command == "sd-export" || msCard || cfCard) {
        // Large cards take a while; the core reports each percent and stops on cancel.
        delete cardProgress;
        cardProgress = new QProgressDialog(command.endsWith("-create") ? tr("Making the card…") :
                                           command.endsWith("-insert") ? tr("Inserting the image…") : tr("Exporting the image…"),
                                           tr("Cancel"), 0, 1000, this);
        cardProgress->setObjectName("cardProgress");
        cardProgress->setWindowTitle(msCard ? tr("Memory Stick") : cfCard ? tr("External CF") : tr("SD card"));
        cardProgress->setWindowModality(Qt::WindowModal);
        cardProgress->setAutoClose(false); cardProgress->setAutoReset(false);
        cardProgress->setMinimumDuration(500);
        cardProgress->setValue(0);
        connect(cardProgress, &QProgressDialog::canceled, this, [this] { client.cancelFiles(); });
    } else if (QStringList{"psion-sync", "psion-backup", "psion-restore", "psion-put", "psion-get"}.contains(command)) {
        // The core stops these between slices; no percent is reported, so the bar just runs.
        delete cardProgress;
        cardProgress = new QProgressDialog(command == "psion-sync" ? tr("Syncing…") :
                                           command == "psion-backup" ? tr("Backing up C:…") :
                                           command == "psion-restore" ? tr("Restoring C:…") : tr("Copying files…"),
                                           tr("Cancel"), 0, 0, this);
        cardProgress->setObjectName("cardProgress");
        cardProgress->setWindowTitle(tr("Psion"));
        cardProgress->setWindowModality(Qt::WindowModal);
        cardProgress->setAutoClose(false); cardProgress->setAutoReset(false);
        cardProgress->setMinimumDuration(500);
        connect(cardProgress, &QProgressDialog::canceled, this, [this] { client.cancelFiles(); });
    }
    return true;
}
void MainWindow::stop(bool closeApp) {
    closeAfterStop = closeAfterStop || closeApp;
    if (!client.running()) { if (closeApp) { allowClose = true; close(); } return; }
    if (stopping) return;
    stopping = true; client.cancelFiles(); refresh();
    if (zaurusPcLink->isVisible()) zaurusPcLink->reject();
    if (exchangeDialog) exchangeDialog->reject();
    else if (client.available() && exchangeStage == ExchangeStage::None && zaurusRemoteKey.isEmpty()) save();
    else notify(tr("Waiting to save the session…"));
}
void MainWindow::askStop(const QString& message) {
    const auto answer = QMessageBox::warning(this, tr("Session Was Not Saved"),
        message + "\n\n" + tr("Retry saving, keep Frond open, or discard changes?"),
        QMessageBox::Retry | QMessageBox::Cancel | QMessageBox::Discard, QMessageBox::Retry);
    if (answer == QMessageBox::Retry) save();
    else if (answer == QMessageBox::Discard) send("quit");
    else {
        stopping = closeAfterStop = false;
        refresh();
    }
}
// The device the controls follow: the running one, else the TX (nothing greyed).
frondFirmware::Device MainWindow::currentDevice() const {
    if (client.running()) return runningDevice;
    return frondFirmware::Device::tx;
}
QString MainWindow::deviceLabel() const {
    return frondFirmware::deviceName(runningDevice);
}
bool MainWindow::event(QEvent* event) {
    if (event->type() == QEvent::ScreenChangeInternal) danaView.setDensity(devicePixelRatioF());
    return QMainWindow::event(event);
}
void MainWindow::showZaurusHardware(const QString& state) {
    if (!frondFirmware::isZaurus(runningDevice)) return;
    const auto lid = zaurusLid->findData(state.section(' ', 0, 0));
    const bool locked = state.section(' ', 1, 1) == "locked";
    if (lid == zaurusLid->currentIndex() && locked == zaurusBatteryDoor->isChecked()) return;
    zaurusLid->setCurrentIndex(lid);
    zaurusBatteryDoor->setChecked(locked);
    refresh();
}

void MainWindow::showDevice(const QString& id) {
    runningDevice = frondFirmware::deviceFromId(id);
    if (runningDevice == frondFirmware::Device::automatic) runningDevice = frondFirmware::Device::tx;
    if (!frondFirmware::capabilities(runningDevice).serial) showSerial("off");
    refresh();
}
// Shown without a nested event loop, so it can be called from the client's process and socket
// signals: an exec() there let the client delete its socket while the socket was still in use.
void MainWindow::failure(const QString& message, const QString& details) {
    if (failureBox && failureBox->isVisible()) {
        if (!failureBox->text().contains(message)) failureBox->setText(failureBox->text() + "\n\n" + message);
        if (!details.isEmpty() && failureBox->detailedText().isEmpty()) failureBox->setDetailedText(details);
        return;
    }
    auto* box = new QMessageBox(QMessageBox::Critical, tr("Frond"), message, QMessageBox::Ok, this);
    if (!details.isEmpty()) box->setDetailedText(details);
    connect(box, &QDialog::finished, box, &QObject::deleteLater);
    failureBox = box;
    box->open();
}
void MainWindow::closeEvent(QCloseEvent* event) {
    if (allowClose || !client.running()) {
        settings.setValue("windowGeometry", listGeometry.isEmpty() ? saveGeometry() : listGeometry);
        event->accept();
        return;
    }
    event->ignore(); stop(true);
}

bool MainWindow::memoryStick() const {
    return deviceProfileStorageSlot5(frondFirmware::profile(currentDevice())) == DeviceStorageSlot5::memoryStick;
}
bool MainWindow::storageSupported() const {
    if (frondFirmware::linkedCards(currentDevice())) return true;
    const auto& frontend = frondFirmware::profile(currentDevice()).frontend;
    return memoryStick() ? frontend.memoryStick : frontend.sdSlot;
}
QString MainWindow::cardCommand(const char* operation, int n) const {
    QString op = QLatin1String(operation);
    if (n == compactFlashSlot) return QStringLiteral("cf-") + op;
    // frond-68k inserts an ejected card with insert and takes a card file in with attach.
    if (frondFirmware::runs68k(currentDevice())) {
        if (op == "reinsert") op = QStringLiteral("insert");
        else if (op == "put-in") op = QStringLiteral("attach");
    }
    return (n ? QStringLiteral("sd2-") : memoryStick() ? QStringLiteral("ms-") : QStringLiteral("sd-")) + op;
}
QString MainWindow::putInArgument(int n, const QString& identity, bool protect, bool inserted) const {
    if (frondFirmware::runs68k(currentDevice())) return frondCards::attachArgument(sessionFolder(), runningMachineDir(), n);
    auto argument = identity + (protect ? QStringLiteral(" protected") : QStringLiteral(" writable"));
    if (!inserted && (n == compactFlashSlot || frondFirmware::isZaurus(runningDevice))) argument += QStringLiteral(" ejected");
    return argument;
}
bool MainWindow::secondSlot() const { return frondCards::secondSlot(currentDevice()); }
bool MainWindow::putInStartCard() {
    if (stopping || busy || secondStartPending || firstStartPending || cardMove.stage != CardMove::None || exchangeStage != ExchangeStage::None) return false;
    while (!startCards.isEmpty()) {
        const int n = frondCards::slotCount - int(startCards.size());
        const auto id = startCards.takeFirst();
        if (id.isEmpty() || present(n) || (n ? !sd2Known : !sdKnown)) continue;
        cardSlot = n;
        changeCard(id);
        if (cardMove.stage != CardMove::None) return true;
    }
    return false;
}
void MainWindow::beginExchange(int n) {
    if (!client.available() || stopping || !present(n) || exchangeStage != ExchangeStage::None || cardMove.stage != CardMove::None) return;
    if (frondFirmware::isZaurus(runningDevice) && inserted(n)) return;
    if (inserted(n) && QMessageBox::question(this, tr("Open the card's files?"),
            tr("Close any files open on the device first. The card is ejected while Files is open and goes back in when you close it."),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) return;
    // The Palm window can request shutdown while the confirmation is open.
    if (!client.available() || stopping || !present(n) || exchangeStage != ExchangeStage::None || cardMove.stage != CardMove::None) return;
    cardSlot = n;
    exchangeWasInserted = inserted(n);
    exchangeIdentity.clear();
    if (inserted(n)) { exchangeStage = ExchangeStage::Eject; send(cardCommand("eject")); }
    else { exchangeStage = ExchangeStage::Save; savingPath = sessionPath; send("save", sessionPath); }
}
void MainWindow::endExchange() {
    if (exchangeDialog) {
        // Closing it here must not start a put-in.
        auto* dialog = exchangeDialog.data();
        exchangeDialog = nullptr;
        dialog->closeCard();
        dialog->disconnect(this);
        dialog->close();
    }
    exchangeStage = ExchangeStage::None; exchangeIdentity.clear();
    if (cardSlot == compactFlashSlot) cardSlot = 0;
    busy = false; refresh();
    if (cardsWindow) cardsWindow->refresh();
}
void MainWindow::exchangeResult(bool ok, const QString& message) {
    const auto stage = exchangeStage;
    if (ok && stage == ExchangeStage::TakeOut) {
        const auto parts = message.split(' ');
        exchangeIdentity = parts.value(0).size() == 64 ? parts.value(0) : QString(64, '0');
        exchangeProtected = parts.value(1) == "protected";
        // frond-68k only says taken-out: the card's protection is its Cards entry's.
        if (frondFirmware::runs68k(runningDevice)) {
            frondCards::Card card;
            const auto slot = frondCards::readSlot(runningMachineDir(), cardSlot);
            exchangeProtected = frondCards::readCard(frondCards::entryDir(frondCards::libraryFor(sessionFolder()), slot.card), &card) &&
                                card.writeProtected;
        }
    }
    // Stopping with the card out: it goes back in before the final save.
    if (ok && stopping && stage == ExchangeStage::TakeOut) {
        exchangeStage = ExchangeStage::PutIn;
        if (!send(cardCommand("put-in", cardSlot), putInArgument(cardSlot, exchangeIdentity, exchangeProtected, exchangeWasInserted))) { endExchange(); save(); }
        return;
    }
    if (!ok || stopping) {
        const bool reinsert = !ok && !stopping && exchangeWasInserted && (stage == ExchangeStage::Save || stage == ExchangeStage::TakeOut);
        const int n = cardSlot;
        endExchange();
        if (!ok && stage == ExchangeStage::PutIn)
            failure(tr("Couldn't put the card back in. It's kept in the machine and goes in at the next start. %1").arg(message));
        else if (!ok) failure(message);
        if (reinsert && client.available()) send(cardCommand("reinsert", n));
        if (stopping) save();
        return;
    }
    if (stage == ExchangeStage::Eject) {
        exchangeStage = ExchangeStage::Save; savingPath = sessionPath; send("save", sessionPath);
    } else if (stage == ExchangeStage::Save) {
        // The working session is saved; as for any save, except that swap stays set from here
        // until the card is back in, so a machine that dies meanwhile loads it from the folder.
        savingPath.clear();
        settings.setValue("lastSession", sessionPath); settings.sync();
        QFile::remove(frondSessions::markerPath(sessionPath));
        QFile::remove(frondSessions::workPath(sessionPath));
        const auto dir = runningMachineDir();
        if (cardSlot == compactFlashSlot) {
            const auto cards = frondCards::descriptorsOf(sessionPath);
            const auto cf = std::find_if(cards.cbegin(), cards.cend(), [](const auto& d) { return d.kind == 6; });
            if (cf == cards.cend() || !frondSessions::writeZaurusCfSwap(dir,
                    {cf->identity.toHex(), cf->writeProtected, exchangeWasInserted})) {
                exchangeResult(false, tr("Couldn't open the card."));
                return;
            }
        } else {
            auto slot = frondCards::readSlot(dir, cardSlot);
            if (!slot.swap) {
                slot.present = true;
                slot.swap = true;
                if (!frondCards::writeSlot(dir, slot, cardSlot)) { exchangeResult(false, tr("Couldn't open the card.")); return; }
            }
        }
        exchangeStage = ExchangeStage::TakeOut;
        if (!send(cardCommand("take-out"))) exchangeResult(false, tr("Couldn't reach the emulator."));
    } else if (stage == ExchangeStage::TakeOut) {
        exchangeStage = ExchangeStage::Open;
        openExchangeCard();
    } else if (stage == ExchangeStage::PutIn) {
        if (!exchangeWasInserted && !frondFirmware::isZaurus(runningDevice)) {
            exchangeStage = ExchangeStage::EjectAgain;
            if (!send(cardCommand("eject"))) exchangeResult(false, tr("Couldn't reach the emulator."));
            return;
        }
        endExchange();
        notify(exchangeWasInserted ? tr("Card put back in.") : tr("Card put back in, ejected."));
    } else if (stage == ExchangeStage::EjectAgain) {
        endExchange();
        notify(tr("Card put back in, ejected."));
    }
}
// The card is out of the core in the machine folder's card file (sd.frondsd, ms.frondms or
// ms.frondmsp): opens it in Files.
void MainWindow::openExchangeCard() {
    const auto dir = runningMachineDir();
    const auto path = cardSlot == compactFlashSlot ? dir + '/' + frondSessions::zaurusExternalCf
                      : cardSlot ? dir + "/sd2.frondsd" : !memoryStick() ? dir + "/sd.frondsd"
                      : QFileInfo::exists(dir + "/ms.frondms") ? dir + "/ms.frondms" : dir + "/ms.frondmsp";
    std::unique_ptr<frondCardFile::CardFile> card;
    QString error;
    try {
        card = frondCardFile::CardFile::open(path, !exchangeProtected);
        frondCardFile::FatImage check(*card);
    } catch (const frondCardFile::Error& e) {
        error = e.message;
        card.reset();
    }
    if (!error.isEmpty()) {
        // The card goes back in as it was.
        failure(error);
        exchangeClosed();
        return;
    }
    auto* dialog = new CardFilesWindow(std::move(card), runningCardName(cardSlot), this);
    dialog->deleteOnClose = true;
    dialog->setWindowModality(Qt::WindowModal);
    exchangeDialog = dialog;
    connect(dialog, &QDialog::finished, this, &MainWindow::exchangeClosed);
    refresh();
    dialog->QDialog::open();
}
// Files closed: the card file is closed and goes back in the Palm.
void MainWindow::exchangeClosed() {
    if (exchangeDialog) exchangeDialog->closeCard();
    exchangeDialog = nullptr;
    if (exchangeStage != ExchangeStage::Open) return;
    if (!client.available()) {
        endExchange();
        failure(tr("The emulator stopped. The card is kept in the machine and goes in at the next start."));
        return;
    }
    exchangeStage = ExchangeStage::PutIn;
    if (!send(cardCommand("put-in", cardSlot), putInArgument(cardSlot, exchangeIdentity, exchangeProtected, exchangeWasInserted)))
        exchangeResult(false, tr("Couldn't reach the emulator."));
}

// ---- Cards on the running machine ----

QString MainWindow::runningMachineDir() const {
    return client.running() && !sessionPath.isEmpty() ? frondSessions::machineDirOf(sessionPath) : QString();
}
// The card in slot n by its Cards name; one that isn't in Cards yet by its type.
QString MainWindow::runningCardName(int n) const {
    // Files names the card while it's taken out for the exchange.
    if (!present(n) && (exchangeStage == ExchangeStage::None || cardSlot != n)) return tr("No card");
    if (n == compactFlashSlot) return tr("External CF");
    const auto dir = runningMachineDir();
    const auto slot = frondCards::readSlot(dir, n);
    frondCards::Card card;
    if (!slot.card.isEmpty() && frondCards::readCard(frondCards::entryDir(frondCards::libraryFor(sessionFolder()), slot.card), &card))
        return card.name;
    const auto file = frondCards::cardFileIn(dir, n);
    return frondCards::kindName(file.isEmpty() ? (memoryStick() && !n ? QStringLiteral("ms") : QStringLiteral("sd")) : frondCards::kindOfFile(file));
}
CardsWindow* MainWindow::showCards() {
    if (!cardsWindow) {
        auto* w = new CardsWindow(sessionFolder(), this);
        w->setAttribute(Qt::WA_DeleteOnClose);
        w->runningMachine = [this] { return runningMachineDir(); };
        w->exchangeOpen = [this] { return exchangeStage != ExchangeStage::None || cardMove.stage != CardMove::None; };
        w->takeOutRunning = [this](const QString& id) {
            if (!client.available() || busy || cardMove.stage != CardMove::None || exchangeStage != ExchangeStage::None) return;
            for (int n = 0; n < frondCards::slotCount; ++n)
                if (present(n) && frondCards::readSlot(runningMachineDir(), n).card == id) {
                    cardSlot = n;
                    changeCard({});
                    return;
                }
        };
        w->changed = [this] { refreshSessions(); refresh(); };
        cardsWindow = w;
        // The rows were made before the window knew its running machine.
        w->refresh();
    }
    cardsWindow->show();
    cardsWindow->raise();
    cardsWindow->activateWindow();
    return cardsWindow;
}
void MainWindow::pickCard(int n) {
    if (!client.available() || busy || stopping || exchangeStage != ExchangeStage::None || cardMove.stage != CardMove::None) return;
    const auto dir = runningMachineDir();
    const auto slot = frondCards::readSlot(dir, n);
    const auto current = present(n) ? slot.card : QString();
    CardPickerDialog dialog(sessionFolder(), dir, runningDevice, current, this, n);
    if (dialog.exec() != QDialog::Accepted) return;
    if (cardsWindow) cardsWindow->refresh();
    if (!client.available() || busy || stopping || exchangeStage != ExchangeStage::None || cardMove.stage != CardMove::None) return;
    const auto chosen = dialog.chosen();
    if (chosen == current && (present(n) || chosen.isEmpty())) return refresh();
    cardSlot = n;
    changeCard(chosen);
}
// Each step goes through the core so the card's writes reach its file before it moves: eject (with
// the usual confirmation), take out, then put the new card in.
void MainWindow::changeCard(const QString& in) {
    if (frondFirmware::isZaurus(runningDevice) && inserted(cardSlot))
        return failure(tr("Unmount the SD card in the Zaurus and eject it before changing cards."));
    cardMove = {CardMove::None, in};
    if (present(cardSlot) && inserted(cardSlot)) {
        if (QMessageBox::question(this, tr("Eject the card?"), tr("Close any files open on the device first."),
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) {
            cardMove = {};
            return refresh();
        }
        if (!client.available() || busy) { cardMove = {}; return; }
        cardMove.stage = CardMove::Eject;
        if (!send(cardCommand("eject"))) cardMove = {};
        return;
    }
    if (present(cardSlot)) {
        cardMove.stage = CardMove::TakeOut;
        if (!send(cardCommand("take-out"))) cardMove = {};
        return;
    }
    if (!in.isEmpty()) putInCard(in);
    else cardMove = {};
}
void MainWindow::putInCard(const QString& in) {
    const auto library = frondCards::libraryFor(sessionFolder());
    QString error;
    frondCards::Card card;
    {
        frondCards::LibraryLock lock(library);
        error = !lock.ok ? frondCards::busyMessage() : frondCards::toMachine(library, in, runningMachineDir(), cardSlot);
        if (error.isEmpty() && !frondCards::readCard(frondCards::entryDir(library, in), &card)) error = tr("Couldn't find that card.");
    }
    if (!error.isEmpty()) {
        cardMove = {};
        refresh();
        return failure(error);
    }
    cardMove = {CardMove::PutIn, in};
    const auto argument = putInArgument(cardSlot, QString::fromLatin1(card.identity.leftJustified(32, '\0', true).toHex()), card.writeProtected);
    if (!send(cardCommand("put-in"), argument)) cardMoveFailed(cardCommand("put-in"), tr("Couldn't reach the device."));
    if (cardsWindow) cardsWindow->refresh();
}
// True when the result was a step of a card move and has been dealt with.
bool MainWindow::continueCardMove(const QString& command, const QString& message) {
    if (cardMove.stage == CardMove::Eject && command == cardCommand("eject")) {
        cardMove.stage = CardMove::TakeOut;
        if (!send(cardCommand("take-out"))) cardMove = {};
        return true;
    }
    if (cardMove.stage == CardMove::TakeOut && command == cardCommand("take-out")) {
        // The core settled the card in the folder's file: it goes to the drawer with the serial and
        // protection the core reports. A card that isn't in Cards yet gets its entry first.
        const auto dir = runningMachineDir();
        const auto library = frondCards::libraryFor(sessionFolder());
        const auto parts = message.split(' ');
        QString error;
        {
            frondCards::LibraryLock lock(library);
            if (!lock.ok) error = frondCards::busyMessage();
            else {
                auto slot = frondCards::readSlot(dir, cardSlot);
                frondCards::Card card;
                const auto file = frondCards::cardFileIn(dir, cardSlot);
                if (file.isEmpty()) error = tr("Couldn't find the card's file.");
                else if (slot.card.isEmpty() || !frondCards::readCard(frondCards::entryDir(library, slot.card), &card)) {
                    slot.present = true;
                    if (!frondCards::moveIn(library, dir, file, slot, {}, &card, false, cardSlot)) error = tr("Couldn't move the card into Cards.");
                }
                if (error.isEmpty()) {
                    // The core's serial, unless another card has it (then the card keeps the new one it got).
                    if (parts.size() == 2 && parts[0].size() == 64) {
                        const auto reported = QByteArray::fromHex(parts[0].toLatin1());
                        if (!frondCards::identityUsed(library, reported, card.id)) card.identity = reported;
                    }
                    // frond-68k only says taken-out; the entry keeps its protection.
                    if (parts.size() == 2) card.writeProtected = parts.value(1) == "protected";
                    frondCards::writeCard(frondCards::entryDir(library, card.id), card);
                    error = frondCards::toDrawer(library, dir, card.id, cardSlot);
                }
            }
        }
        const auto in = cardMove.in;
        cardMove = {};
        if (!error.isEmpty()) {
            refresh();
            failure(error);
            return true;
        }
        if (cardsWindow) cardsWindow->refresh();
        if (!in.isEmpty()) putInCard(in);
        else {
            refresh();
            notify(tr("Card taken out."));
        }
        return true;
    }
    if (cardMove.stage == CardMove::PutIn && command == cardCommand("put-in")) {
        cardMove = {};
        if (cardsWindow) cardsWindow->refresh();
        return false;  // the usual follow-ups (protection for a stick) run
    }
    return false;
}
void MainWindow::cardMoveFailed(const QString& command, const QString& message) {
    // A card moved in that the core couldn't open goes back to the drawer.
    if (cardMove.stage == CardMove::PutIn && command == cardCommand("put-in")) {
        const auto library = frondCards::libraryFor(sessionFolder());
        frondCards::LibraryLock lock(library);
        if (lock.ok) frondCards::toDrawer(library, runningMachineDir(), cardMove.in, cardSlot);
    }
    cardMove = {};
    refresh();
    if (cardsWindow) cardsWindow->refresh();
    failure(message);
}
