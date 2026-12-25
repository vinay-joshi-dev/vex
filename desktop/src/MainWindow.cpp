#include "chronovault/desktop/MainWindow.hpp"

#include "chronovault/desktop/pages/AllPages.hpp"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFile>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QShortcut>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>

static void ensureDesktopResourcesInitialized() {
    static bool initialized = false;
    if (!initialized) {
        Q_INIT_RESOURCE(resources);
        initialized = true;
    }
}

namespace chronovault::desktop {

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent),
      controller_(new VaultController(this)) {
    ensureDesktopResourcesInitialized();
    if (auto* app = qobject_cast<QApplication*>(QApplication::instance());
        app != nullptr && app->styleSheet().isEmpty()) {
        QFile qss(QStringLiteral(":/chronovault/styles/dark_graphite.qss"));
        if (qss.open(QIODevice::ReadOnly)) {
            app->setStyleSheet(QString::fromUtf8(qss.readAll()));
        }
    }
    setWindowTitle(QStringLiteral("ChronoVault — Versioned Storage Engine"));
    resize(1280, 820);
    setMinimumSize(1024, 680);

    setupUi();
    setupShortcuts();

    connect(controller_, &VaultController::statusUpdated, this, &MainWindow::onStatusUpdated);
    connect(controller_, &VaultController::busyChanged, this, &MainWindow::onBusyChanged);
    connect(controller_, &VaultController::progressUpdated, this, &MainWindow::onProgressUpdated);
    connect(controller_, &VaultController::operationFailed, this, &MainWindow::onOperationFailed);
    connect(controller_, &VaultController::vaultClosed, this, [this]() {
        top_vault_path_->setText(QStringLiteral("No vault open"));
        top_lock_badge_->setText(QStringLiteral("IDLE"));
        overview_page_->clearVault();
    });

    connect(controller_, &VaultController::scanCompleted, sources_page_, &SourcesPage::updateScanResult);
    connect(controller_, &VaultController::snapshotCreated, sources_page_, &SourcesPage::updateSnapshotCreated);
    connect(controller_, &VaultController::snapshotInspected, explorer_page_, &ExplorerPage::updateInspection);
    connect(controller_, &VaultController::historyLoaded, explorer_page_, &ExplorerPage::updateHistory);
    connect(controller_, &VaultController::diffComputed, timeline_page_, &TimelinePage::updateDiff);
    connect(controller_, &VaultController::chunksLoaded, inspector_page_, &InspectorPage::updateChunks);
    connect(controller_, &VaultController::verificationCompleted, integrity_page_, &IntegrityPage::updateVaultVerification);
    connect(controller_, &VaultController::singleVerificationCompleted, integrity_page_, &IntegrityPage::updateSingleVerification);
    connect(controller_, &VaultController::recoveryCompleted, integrity_page_, &IntegrityPage::updateRecoveryReport);
    connect(controller_, &VaultController::restoreConflictsChecked, restore_page_, &RestorePage::onConflictsChecked);
    connect(controller_, &VaultController::restoreCompleted, restore_page_, &RestorePage::onRestoreCompleted);
    connect(controller_, &VaultController::logEntryReceived, settings_page_, &SettingsPage::appendLog);
    connect(controller_, &VaultController::gcCompleted, this, [this](const GcReport& rep) {
        status_label_->setText(
            QString("GC reclaimed %1 unreferenced & %2 orphan chunk(s)")
                .arg(rep.unreferenced_db_chunks_removed)
                .arg(rep.orphan_disk_chunks_removed));
    });
}

void MainWindow::setupUi() {
    auto* central = new QWidget(this);
    central->setObjectName(QStringLiteral("CentralRoot"));
    central->setAutoFillBackground(true);
    setCentralWidget(central);

    auto* outer = new QHBoxLayout(central);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    // Left Navigation Rail
    auto* nav_rail = new QFrame(central);
    nav_rail->setObjectName(QStringLiteral("NavRail"));
    auto* nav_lay = new QVBoxLayout(nav_rail);
    nav_lay->setContentsMargins(12, 16, 12, 12);
    nav_lay->setSpacing(4);

    auto* brand = new QLabel(QStringLiteral("CHRONOVAULT"), nav_rail);
    brand->setObjectName(QStringLiteral("NavBrandTitle"));
    auto* sub = new QLabel(QStringLiteral("CAS Versioned Storage"), nav_rail);
    sub->setObjectName(QStringLiteral("NavBrandSub"));
    nav_lay->addWidget(brand);
    nav_lay->addWidget(sub);
    nav_lay->addSpacing(14);

    nav_group_ = new QButtonGroup(this);
    nav_group_->setExclusive(true);

    struct NavDef {
        QString label;
        QString icon_path;
    };
    const QList<NavDef> items = {
        {QStringLiteral("Overview"), QStringLiteral(":/chronovault/icons/overview.svg")},
        {QStringLiteral("Sources"), QStringLiteral(":/chronovault/icons/sources.svg")},
        {QStringLiteral("Snapshot Explorer"), QStringLiteral(":/chronovault/icons/explorer.svg")},
        {QStringLiteral("Timeline"), QStringLiteral(":/chronovault/icons/timeline.svg")},
        {QStringLiteral("Storage Inspector"), QStringLiteral(":/chronovault/icons/storage.svg")},
        {QStringLiteral("Integrity Center"), QStringLiteral(":/chronovault/icons/integrity.svg")},
        {QStringLiteral("Restore Center"), QStringLiteral(":/chronovault/icons/restore.svg")},
        {QStringLiteral("Settings"), QStringLiteral(":/chronovault/icons/settings.svg")},
    };

    for (int i = 0; i < items.size(); ++i) {
        auto* btn = new QPushButton(QIcon(items[i].icon_path), items[i].label, nav_rail);
        btn->setProperty("navItem", true);
        btn->setCheckable(true);
        btn->setIconSize(QSize(16, 16));
        nav_group_->addButton(btn, i);
        nav_lay->addWidget(btn);
        if (i == 0) btn->setChecked(true);
    }

    nav_lay->addStretch();
    auto* shortcut_hint = new QLabel(QStringLiteral("Ctrl+1..8  Switch view\nCtrl+O  Open vault"), nav_rail);
    shortcut_hint->setProperty("role", "muted");
    nav_lay->addWidget(shortcut_hint);
    outer->addWidget(nav_rail);

    // Right Main Area
    auto* right_col = new QVBoxLayout();
    right_col->setContentsMargins(0, 0, 0, 0);
    right_col->setSpacing(0);

    // Top Vault Bar
    auto* top_bar = new QFrame(central);
    top_bar->setObjectName(QStringLiteral("TopVaultBar"));
    auto* top_lay = new QHBoxLayout(top_bar);
    top_lay->setContentsMargins(16, 8, 16, 8);
    top_lay->setSpacing(10);

    auto* lbl_vault = new QLabel(QStringLiteral("VAULT:"), top_bar);
    lbl_vault->setProperty("role", "panelHeader");
    top_vault_path_ = new QLabel(QStringLiteral("No vault open"), top_bar);
    top_vault_path_->setProperty("role", "mono");

    top_lock_badge_ = new QLabel(QStringLiteral("IDLE"), top_bar);
    top_lock_badge_->setProperty("role", "muted");

    auto* btn_open = new QPushButton(QStringLiteral("Open Vault..."), top_bar);
    auto* btn_new = new QPushButton(QStringLiteral("New Vault..."), top_bar);
    connect(btn_open, &QPushButton::clicked, this, &MainWindow::onOpenVaultDialog);
    connect(btn_new, &QPushButton::clicked, this, &MainWindow::onNewVaultDialog);

    top_lay->addWidget(lbl_vault);
    top_lay->addWidget(top_vault_path_, 1);
    top_lay->addWidget(top_lock_badge_);
    top_lay->addWidget(btn_open);
    top_lay->addWidget(btn_new);
    right_col->addWidget(top_bar);

    // Stacked Pages
    stack_ = new QStackedWidget(central);
    overview_page_ = new OverviewPage(controller_, stack_);
    sources_page_ = new SourcesPage(controller_, stack_);
    explorer_page_ = new ExplorerPage(controller_, stack_);
    timeline_page_ = new TimelinePage(controller_, stack_);
    inspector_page_ = new InspectorPage(controller_, stack_);
    integrity_page_ = new IntegrityPage(controller_, stack_);
    restore_page_ = new RestorePage(controller_, stack_);
    settings_page_ = new SettingsPage(controller_, stack_);

    stack_->addWidget(overview_page_);
    stack_->addWidget(sources_page_);
    stack_->addWidget(explorer_page_);
    stack_->addWidget(timeline_page_);
    stack_->addWidget(inspector_page_);
    stack_->addWidget(integrity_page_);
    stack_->addWidget(restore_page_);
    stack_->addWidget(settings_page_);
    right_col->addWidget(stack_, 1);

    // Bottom Status Bar
    auto* bot_bar = new QFrame(central);
    bot_bar->setObjectName(QStringLiteral("BottomStatusBar"));
    auto* bot_lay = new QHBoxLayout(bot_bar);
    bot_lay->setContentsMargins(16, 6, 16, 6);
    bot_lay->setSpacing(10);

    status_label_ = new QLabel(QStringLiteral("Ready"), bot_bar);
    status_label_->setProperty("role", "muted");
    progress_bar_ = new QProgressBar(bot_bar);
    progress_bar_->setFixedWidth(220);
    progress_bar_->setVisible(false);
    btn_cancel_ = new QPushButton(QStringLiteral("Cancel"), bot_bar);
    btn_cancel_->setVisible(false);
    connect(btn_cancel_, &QPushButton::clicked, controller_, &VaultController::cancelCurrentOperation);

    bot_lay->addWidget(status_label_, 1);
    bot_lay->addWidget(progress_bar_);
    bot_lay->addWidget(btn_cancel_);
    right_col->addWidget(bot_bar);

    outer->addLayout(right_col, 1);

    connect(nav_group_, &QButtonGroup::idClicked, this, &MainWindow::switchPage);
    connect(overview_page_, &OverviewPage::openVaultRequested, this, &MainWindow::onOpenVaultDialog);
    connect(overview_page_, &OverviewPage::newVaultRequested, this, &MainWindow::onNewVaultDialog);
    connect(overview_page_, &OverviewPage::navigateToIntegrityRequested, this, [this]() { switchPage(5); });
    connect(overview_page_, &OverviewPage::navigateToSnapshotsRequested, this, [this]() { switchPage(2); });

    connect(explorer_page_, &ExplorerPage::restoreRequested, this, [this](qint64 sid, const QString& path) {
        restore_page_->prefillTarget(sid, path);
        switchPage(6);
    });
    connect(timeline_page_, &TimelinePage::inspectSnapshotRequested, this, [this](qint64 sid) {
        explorer_page_->selectSnapshot(sid);
        switchPage(2);
    });
}

void MainWindow::setupShortcuts() {
    for (int i = 0; i < 8; ++i) {
        auto* sc = new QShortcut(QKeySequence(QString("Ctrl+%1").arg(i + 1)), this);
        connect(sc, &QShortcut::activated, this, [this, i]() { switchPage(i); });
    }
    connect(new QShortcut(QKeySequence::Open, this), &QShortcut::activated, this, &MainWindow::onOpenVaultDialog);
    connect(new QShortcut(QKeySequence::New, this), &QShortcut::activated, this, &MainWindow::onNewVaultDialog);
    connect(new QShortcut(QKeySequence(Qt::Key_F5), this), &QShortcut::activated, controller_, &VaultController::refreshStatus);
}

void MainWindow::switchPage(int index) {
    if (index < 0 || index >= stack_->count()) return;
    stack_->setCurrentIndex(index);
    if (auto* btn = nav_group_->button(index)) {
        btn->setChecked(true);
    }
}

void MainWindow::openVaultPath(const QString& path) {
    controller_->openVault(path);
}

void MainWindow::onOpenVaultDialog() {
    const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Open ChronoVault Directory"));
    if (dir.isEmpty()) return;
    controller_->openVault(dir);
}

void MainWindow::onNewVaultDialog() {
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Initialize New ChronoVault"));
    dlg.setMinimumWidth(480);
    auto* lay = new QFormLayout(&dlg);
    lay->setSpacing(10);

    auto* dir_row = new QHBoxLayout();
    auto* edit_dir = new QLineEdit(&dlg);
    auto* btn_browse = new QPushButton(QStringLiteral("Browse..."), &dlg);
    connect(btn_browse, &QPushButton::clicked, &dlg, [&]() {
        const QString d = QFileDialog::getExistingDirectory(&dlg, QStringLiteral("Select Vault Directory"));
        if (!d.isEmpty()) edit_dir->setText(d);
    });
    dir_row->addWidget(edit_dir, 1);
    dir_row->addWidget(btn_browse);

    auto* chk_enc = new QCheckBox(QStringLiteral("Encrypt chunks (XChaCha20-Poly1305 + Argon2id)"), &dlg);
    auto* edit_pw = new QLineEdit(&dlg);
    edit_pw->setEchoMode(QLineEdit::Password);
    edit_pw->setEnabled(false);
    connect(chk_enc, &QCheckBox::toggled, edit_pw, &QLineEdit::setEnabled);

    auto* spin_level = new QSpinBox(&dlg);
    spin_level->setRange(1, 19);
    spin_level->setValue(3);

    lay->addRow(QStringLiteral("Vault Directory:"), dir_row);
    lay->addRow(QStringLiteral("Zstd Compression Level:"), spin_level);
    lay->addRow(QString(), chk_enc);
    lay->addRow(QStringLiteral("Passphrase:"), edit_pw);

    auto* btns = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(btns, &QDialogButtonBox::accepted, &dlg, [&]() {
        if (edit_dir->text().trimmed().isEmpty()) {
            QMessageBox::warning(&dlg, QStringLiteral("Invalid Directory"), QStringLiteral("Select a vault directory."));
            return;
        }
        if (chk_enc->isChecked() && edit_pw->text().isEmpty()) {
            QMessageBox::warning(&dlg, QStringLiteral("Missing Passphrase"), QStringLiteral("Enter a passphrase for encryption."));
            return;
        }
        dlg.accept();
    });
    connect(btns, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    lay->addRow(btns);

    if (dlg.exec() == QDialog::Accepted) {
        VaultSettings s;
        s.encrypted = chk_enc->isChecked();
        s.compression.level = spin_level->value();
        controller_->initVault(edit_dir->text().trimmed(), s, edit_pw->text());
    }
}

void MainWindow::onStatusUpdated(const VaultStatusInfo& status) {
    top_vault_path_->setText(QString::fromUtf8(status.vault_root.generic_u8string().data()));
    if (status.settings.encrypted) {
        top_lock_badge_->setText(status.unlocked ? QStringLiteral("ENCRYPTED • UNLOCKED")
                                                 : QStringLiteral("ENCRYPTED • LOCKED"));
    } else {
        top_lock_badge_->setText(QStringLiteral("LOCAL VAULT"));
    }

    overview_page_->updateStatus(status);
    sources_page_->updateStatus(status);
    explorer_page_->updateStatus(status);
    timeline_page_->updateStatus(status);
    inspector_page_->updateStatus(status);
    integrity_page_->updateStatus(status);
    restore_page_->updateStatus(status);
    settings_page_->updateStatus(status);

    if (status.settings.encrypted && !status.unlocked) {
        bool ok = false;
        const QString pw = QInputDialog::getText(
            this,
            QStringLiteral("Unlock Encrypted Vault"),
            QStringLiteral("Enter vault passphrase:"),
            QLineEdit::Password,
            QString(),
            &ok);
        if (ok && !pw.isEmpty()) {
            controller_->unlockVault(pw);
        }
    }
}

void MainWindow::onBusyChanged(bool busy, const QString& description) {
    progress_bar_->setVisible(busy);
    btn_cancel_->setVisible(busy);
    if (busy) {
        progress_bar_->setRange(0, 0);
        status_label_->setText(description);
    } else {
        progress_bar_->setRange(0, 100);
        progress_bar_->setValue(0);
        if (status_label_->text() == description || status_label_->text().isEmpty()) {
            status_label_->setText(QStringLiteral("Ready"));
        }
    }
}

void MainWindow::onProgressUpdated(const QString& stage, const QString& detail, int percent) {
    status_label_->setText(QString("%1: %2").arg(stage, detail));
    if (percent >= 0) {
        progress_bar_->setRange(0, 100);
        progress_bar_->setValue(percent);
    } else {
        progress_bar_->setRange(0, 0);
    }
}

void MainWindow::onOperationFailed(const QString& title, const QString& detail) {
    status_label_->setText(QString("%1: %2").arg(title, detail));
    QMessageBox::critical(this, title, detail);
}

}  // namespace chronovault::desktop
