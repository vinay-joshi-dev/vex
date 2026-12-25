#include "chronovault/desktop/pages/AllPages.hpp"

#include "chronovault/desktop/FormatUtils.hpp"
#include "chronovault/platform/Platform.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace chronovault::desktop {

RestorePage::RestorePage(VaultController* controller, QWidget* parent)
    : QWidget(parent), controller_(controller) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(20, 16, 20, 16);
    root->setSpacing(12);

    auto* title = new QLabel(QStringLiteral("Restore Center"), this);
    title->setProperty("role", "sectionTitle");
    root->addWidget(title);

    auto* panel = new QFrame(this);
    panel->setProperty("surface", "panel");
    auto* form = new QFormLayout(panel);
    form->setContentsMargins(16, 14, 16, 14);
    form->setSpacing(10);

    snap_combo_ = new QComboBox(panel);
    edit_target_path_ = new QLineEdit(panel);
    edit_target_path_->setPlaceholderText(QStringLiteral("(Leave blank to restore entire snapshot, or specify relative file/dir path)"));

    auto* dest_row = new QHBoxLayout();
    edit_dest_dir_ = new QLineEdit(panel);
    edit_dest_dir_->setPlaceholderText(QStringLiteral("Choose destination directory..."));
    auto* btn_browse = new QPushButton(QStringLiteral("Browse..."), panel);
    connect(btn_browse, &QPushButton::clicked, this, &RestorePage::onBrowseDest);
    dest_row->addWidget(edit_dest_dir_, 1);
    dest_row->addWidget(btn_browse);

    combo_conflict_ = new QComboBox(panel);
    combo_conflict_->addItem(QStringLiteral("Abort on Conflict (Safe Default)"), static_cast<int>(ConflictPolicy::Abort));
    combo_conflict_->addItem(QStringLiteral("Skip Existing Files"), static_cast<int>(ConflictPolicy::Skip));
    combo_conflict_->addItem(QStringLiteral("Rename Restored Conflicts"), static_cast<int>(ConflictPolicy::Rename));
    combo_conflict_->addItem(QStringLiteral("Overwrite Existing (Requires Confirmation)"), static_cast<int>(ConflictPolicy::Overwrite));

    chk_verify_ = new QCheckBox(QStringLiteral("Verify BLAKE3 & Merkle integrity of every restored file"), panel);
    chk_verify_->setChecked(true);
    chk_strip_prefix_ = new QCheckBox(QStringLiteral("Strip target prefix when restoring a single file or subdirectory"), panel);

    form->addRow(QStringLiteral("Source Snapshot:"), snap_combo_);
    form->addRow(QStringLiteral("Target Subpath:"), edit_target_path_);
    form->addRow(QStringLiteral("Destination:"), dest_row);
    form->addRow(QStringLiteral("Conflict Policy:"), combo_conflict_);
    form->addRow(QString(), chk_verify_);
    form->addRow(QString(), chk_strip_prefix_);

    auto* btn_row = new QHBoxLayout();
    btn_row->addStretch();
    btn_restore_ = new QPushButton(QStringLiteral("Inspect Conflicts & Restore"), panel);
    btn_restore_->setProperty("accent", "primary");
    connect(btn_restore_, &QPushButton::clicked, this, &RestorePage::onStartRestore);
    btn_row->addWidget(btn_restore_);
    form->addRow(QString(), btn_row);

    root->addWidget(panel);

    auto* lbl_rep = new QLabel(QStringLiteral("RESTORE & VERIFICATION REPORT"), this);
    lbl_rep->setProperty("role", "panelHeader");
    root->addWidget(lbl_rep);

    report_output_ = new QPlainTextEdit(this);
    report_output_->setReadOnly(true);
    report_output_->setPlaceholderText(QStringLiteral("Restoration progress and post-restore verification results appear here."));
    root->addWidget(report_output_, 1);
}

void RestorePage::updateStatus(const VaultStatusInfo& status) {
    const qint64 prev = snap_combo_->currentData().toLongLong();
    snap_combo_->clear();
    for (const auto& s : status.snapshots) {
        snap_combo_->addItem(
            QString("#%1 — %2 (%3)").arg(s.id).arg(QString::fromStdString(s.name)).arg(format_bytes_qt(s.logical_bytes)),
            static_cast<qlonglong>(s.id));
    }
    const int idx = snap_combo_->findData(prev);
    if (idx >= 0) snap_combo_->setCurrentIndex(idx);
}

void RestorePage::prefillTarget(qint64 snapshotId, const QString& relativePath) {
    const int idx = snap_combo_->findData(snapshotId);
    if (idx >= 0) snap_combo_->setCurrentIndex(idx);
    edit_target_path_->setText(relativePath);
}

void RestorePage::onBrowseDest() {
    const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Select Restore Destination"));
    if (!dir.isEmpty()) {
        edit_dest_dir_->setText(dir);
    }
}

void RestorePage::onStartRestore() {
    const qint64 sid = snap_combo_->currentData().toLongLong();
    if (sid <= 0) {
        QMessageBox::information(this, QStringLiteral("No Snapshot"), QStringLiteral("Select a committed snapshot first."));
        return;
    }
    const QString dest = edit_dest_dir_->text().trimmed();
    if (dest.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Missing Destination"), QStringLiteral("Choose a destination directory."));
        return;
    }

    RestoreOptions opts;
    opts.snapshot_id = sid;
    const QByteArray dest_u8 = dest.toUtf8();
    opts.destination_dir = platform::utf8_to_path(std::string_view(dest_u8.constData(), static_cast<std::size_t>(dest_u8.size())));
    opts.target_relative_path = edit_target_path_->text().trimmed().toStdString();
    opts.conflict_policy = static_cast<ConflictPolicy>(combo_conflict_->currentData().toInt());
    opts.verify_after_restore = chk_verify_->isChecked();
    opts.strip_target_prefix = chk_strip_prefix_->isChecked();

    controller_->inspectRestoreConflicts(opts);
}

void RestorePage::onConflictsChecked(
    const RestoreOptions& options,
    const std::vector<RestoreConflict>& conflicts) {
    if (!conflicts.empty() && options.conflict_policy == ConflictPolicy::Abort) {
        QString msg = QString("Destination contains %1 conflicting file(s), starting with:\n  %2\n\nChange conflict policy to Overwrite, Skip, or Rename to proceed.")
                          .arg(conflicts.size())
                          .arg(QString::fromStdString(conflicts.front().relative_path));
        QMessageBox::warning(this, QStringLiteral("Restore Conflicts Detected"), msg);
        return;
    }

    if (!conflicts.empty() && options.conflict_policy == ConflictPolicy::Overwrite) {
        QString sample;
        const std::size_t show = std::min<std::size_t>(conflicts.size(), 6);
        for (std::size_t i = 0; i < show; ++i) {
            sample += QString("  - %1\n").arg(QString::fromStdString(conflicts[i].relative_path));
        }
        const auto ans = QMessageBox::warning(
            this,
            QStringLiteral("Confirm Overwrite"),
            QString("Overwrite %1 existing file(s) in destination?\n\n%2").arg(conflicts.size()).arg(sample),
            QMessageBox::Yes | QMessageBox::Cancel);
        if (ans != QMessageBox::Yes) {
            return;
        }
    }

    controller_->runRestore(options);
}

void RestorePage::onRestoreCompleted(const RestoreReport& report) {
    QString text = QString("Restore of Snapshot #%1 completed in %2 ms:\n"
                           "  Files Restored: %3  |  Directories Created: %4  |  Symlinks: %5\n"
                           "  Bytes Restored: %6\n"
                           "  Skipped Conflicts: %7  |  Renamed Conflicts: %8\n"
                           "  Post-Restore Verified: %9  |  Verification Failures: %10\n")
                       .arg(report.snapshot_id)
                       .arg(report.duration_ms)
                       .arg(report.files_restored)
                       .arg(report.dirs_created)
                       .arg(report.symlinks_restored)
                       .arg(format_bytes_qt(report.bytes_restored))
                       .arg(report.skipped_conflicts)
                       .arg(report.renamed_conflicts)
                       .arg(report.verified_files)
                       .arg(report.verification_failures);
    for (const auto& w : report.warnings) {
        text += QString("  [WARN] %1\n").arg(QString::fromStdString(w));
    }
    report_output_->setPlainText(text);
}

}  // namespace chronovault::desktop
