#include "chronovault/desktop/pages/AllPages.hpp"

#include "chronovault/desktop/FormatUtils.hpp"

#include <QCheckBox>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

namespace chronovault::desktop {

SettingsPage::SettingsPage(VaultController* controller, QWidget* parent)
    : QWidget(parent), controller_(controller) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(20, 16, 20, 16);
    root->setSpacing(12);

    auto* title = new QLabel(QStringLiteral("Engine Settings & Diagnostic Logs"), this);
    title->setProperty("role", "sectionTitle");
    root->addWidget(title);

    auto* panel = new QFrame(this);
    panel->setProperty("surface", "panel");
    auto* form = new QFormLayout(panel);
    form->setContentsMargins(16, 14, 16, 14);
    form->setSpacing(10);

    lbl_vault_path_ = new QLabel(QStringLiteral("(No vault open)"), panel);
    lbl_vault_path_->setProperty("role", "mono");
    lbl_encryption_state_ = new QLabel(QStringLiteral("-"), panel);

    auto* unlock_row = new QHBoxLayout();
    edit_unlock_pw_ = new QLineEdit(panel);
    edit_unlock_pw_->setEchoMode(QLineEdit::Password);
    edit_unlock_pw_->setPlaceholderText(QStringLiteral("Enter passphrase to unlock encrypted vault..."));
    btn_unlock_ = new QPushButton(QStringLiteral("Unlock"), panel);
    connect(btn_unlock_, &QPushButton::clicked, this, &SettingsPage::onUnlockVault);
    unlock_row->addWidget(edit_unlock_pw_, 1);
    unlock_row->addWidget(btn_unlock_);

    spin_workers_ = new QSpinBox(panel);
    spin_workers_->setRange(0, 64);
    spin_workers_->setSpecialValueText(QStringLiteral("0 (Auto hardware threads)"));

    chk_compress_ = new QCheckBox(QStringLiteral("Enable Zstandard chunk compression"), panel);
    spin_level_ = new QSpinBox(panel);
    spin_level_->setRange(1, 19);

    lbl_chunk_bounds_ = new QLabel(QStringLiteral("16 KiB / 64 KiB / 256 KiB"), panel);
    lbl_chunk_bounds_->setProperty("role", "mono");

    btn_save_ = new QPushButton(QStringLiteral("Save Settings"), panel);
    btn_save_->setProperty("accent", "primary");
    connect(btn_save_, &QPushButton::clicked, this, &SettingsPage::onSaveSettings);

    form->addRow(QStringLiteral("Vault Path:"), lbl_vault_path_);
    form->addRow(QStringLiteral("Encryption:"), lbl_encryption_state_);
    form->addRow(QStringLiteral("Unlock Vault:"), unlock_row);
    form->addRow(QStringLiteral("Pipeline Workers:"), spin_workers_);
    form->addRow(QStringLiteral("Compression:"), chk_compress_);
    form->addRow(QStringLiteral("Zstd Level:"), spin_level_);
    form->addRow(QStringLiteral("FastCDC Bounds:"), lbl_chunk_bounds_);
    form->addRow(QString(), btn_save_);
    root->addWidget(panel);

    auto* lbl_logs = new QLabel(QStringLiteral("STRUCTURED ENGINE LOG STREAM"), this);
    lbl_logs->setProperty("role", "panelHeader");
    root->addWidget(lbl_logs);

    log_view_ = new QPlainTextEdit(this);
    log_view_->setReadOnly(true);
    log_view_->setMaximumBlockCount(1000);
    root->addWidget(log_view_, 1);
}

void SettingsPage::updateStatus(const VaultStatusInfo& status) {
    lbl_vault_path_->setText(QString::fromUtf8(status.vault_root.generic_u8string().data()));
    if (status.settings.encrypted) {
        lbl_encryption_state_->setText(
            status.unlocked ? QStringLiteral("XChaCha20-Poly1305 + Argon2id (Unlocked)")
                            : QStringLiteral("XChaCha20-Poly1305 + Argon2id (LOCKED)"));
        edit_unlock_pw_->setEnabled(!status.unlocked);
        btn_unlock_->setEnabled(!status.unlocked);
    } else {
        lbl_encryption_state_->setText(QStringLiteral("Unencrypted Local Vault"));
        edit_unlock_pw_->setEnabled(false);
        btn_unlock_->setEnabled(false);
    }

    spin_workers_->setValue(static_cast<int>(status.settings.worker_count));
    chk_compress_->setChecked(status.settings.compression.enabled);
    spin_level_->setValue(status.settings.compression.level);
    lbl_chunk_bounds_->setText(
        QString("min %1 / avg %2 / max %3")
            .arg(format_bytes_qt(status.settings.chunking.min_size))
            .arg(format_bytes_qt(status.settings.chunking.avg_size))
            .arg(format_bytes_qt(status.settings.chunking.max_size)));
}

void SettingsPage::onSaveSettings() {
    if (!controller_->hasOpenVault()) return;
    VaultSettings s;
    s.worker_count = static_cast<std::uint32_t>(spin_workers_->value());
    s.compression.enabled = chk_compress_->isChecked();
    s.compression.level = spin_level_->value();
    controller_->updateSettings(s);
}

void SettingsPage::onUnlockVault() {
    const QString pw = edit_unlock_pw_->text();
    if (!pw.isEmpty()) {
        controller_->unlockVault(pw);
        edit_unlock_pw_->clear();
    }
}

void SettingsPage::appendLog(const LogEntry& entry) {
    QString line = QString("%1 [%2] %3: %4")
                       .arg(QString::fromStdString(entry.timestamp))
                       .arg(QString::fromUtf8(log_level_name(entry.level).data()))
                       .arg(QString::fromStdString(entry.component))
                       .arg(QString::fromStdString(entry.message));
    for (const auto& [k, v] : entry.fields) {
        line += QString(" %1=%2").arg(QString::fromStdString(k)).arg(QString::fromStdString(v));
    }
    log_view_->appendPlainText(line);
}

}  // namespace chronovault::desktop
