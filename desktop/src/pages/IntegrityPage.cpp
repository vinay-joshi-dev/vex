#include "chronovault/desktop/pages/AllPages.hpp"

#include "chronovault/desktop/FormatUtils.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace chronovault::desktop {

IntegrityPage::IntegrityPage(VaultController* controller, QWidget* parent)
    : QWidget(parent), controller_(controller) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(20, 16, 20, 16);
    root->setSpacing(12);

    auto* header = new QHBoxLayout();
    auto* title = new QLabel(QStringLiteral("Integrity & Crash Recovery Center"), this);
    title->setProperty("role", "sectionTitle");
    header->addWidget(title);
    header->addStretch();

    snap_combo_ = new QComboBox(this);
    snap_combo_->setMinimumWidth(200);
    chk_deep_verify_ = new QCheckBox(QStringLiteral("Verify Chunk Payloads (BLAKE3 + Decode)"), this);
    chk_deep_verify_->setChecked(true);

    btn_verify_one_ = new QPushButton(QStringLiteral("Verify Snapshot"), this);
    btn_verify_all_ = new QPushButton(QStringLiteral("Verify Full Vault"), this);
    btn_verify_all_->setProperty("accent", "primary");

    connect(btn_verify_one_, &QPushButton::clicked, this, [this]() {
        const qint64 sid = snap_combo_->currentData().toLongLong();
        if (sid > 0) controller_->verifySnapshot(sid, chk_deep_verify_->isChecked());
    });
    connect(btn_verify_all_, &QPushButton::clicked, this, [this]() {
        controller_->verifyVault(chk_deep_verify_->isChecked());
    });

    header->addWidget(snap_combo_);
    header->addWidget(chk_deep_verify_);
    header->addWidget(btn_verify_one_);
    header->addWidget(btn_verify_all_);
    root->addLayout(header);

    status_summary_ = new QLabel(QStringLiteral("Run Merkle & chunk verification to audit storage health."), this);
    status_summary_->setProperty("role", "muted");
    root->addWidget(status_summary_);

    issues_table_ = new QTableWidget(0, 5, this);
    issues_table_->setHorizontalHeaderLabels({
        QStringLiteral("Snapshot"), QStringLiteral("Path"),
        QStringLiteral("Chunk Digest"), QStringLiteral("Error"), QStringLiteral("Detail")
    });
    issues_table_->setAlternatingRowColors(true);
    issues_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    issues_table_->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Stretch);
    issues_table_->verticalHeader()->setVisible(false);
    root->addWidget(issues_table_, 2);

    auto* rec_panel = new QFrame(this);
    rec_panel->setProperty("surface", "panel");
    auto* rec_lay = new QVBoxLayout(rec_panel);
    rec_lay->setContentsMargins(14, 12, 14, 12);
    rec_lay->setSpacing(8);

    auto* rec_top = new QHBoxLayout();
    auto* lbl_rec = new QLabel(QStringLiteral("TRANSACTIONAL RECOVERY & CONSISTENCY"), rec_panel);
    lbl_rec->setProperty("role", "panelHeader");
    recovery_status_ = new QLabel(QStringLiteral("Status: Unknown"), rec_panel);
    btn_recover_ = new QPushButton(QStringLiteral("Run Safe Recovery & Repair"), rec_panel);
    connect(btn_recover_, &QPushButton::clicked, this, [this]() {
        controller_->runRecovery(true);
    });
    rec_top->addWidget(lbl_rec);
    rec_top->addSpacing(12);
    rec_top->addWidget(recovery_status_, 1);
    rec_top->addWidget(btn_recover_);
    rec_lay->addLayout(rec_top);

    recovery_log_ = new QPlainTextEdit(rec_panel);
    recovery_log_->setReadOnly(true);
    recovery_log_->setMaximumHeight(140);
    recovery_log_->setPlaceholderText(QStringLiteral("Recovery diagnostics and repair actions appear here."));
    rec_lay->addWidget(recovery_log_);
    root->addWidget(rec_panel, 1);
}

void IntegrityPage::updateStatus(const VaultStatusInfo& status) {
    snap_combo_->clear();
    for (const auto& s : status.snapshots) {
        snap_combo_->addItem(
            QString("#%1 — %2").arg(s.id).arg(QString::fromStdString(s.name)),
            static_cast<qlonglong>(s.id));
    }

    const auto& d = status.recovery_diagnosis;
    if (d.needs_recovery()) {
        recovery_status_->setText(
            QString("RECOVERY NEEDED: %1 interrupted ops, %2 staging snapshots, %3 temp files, %4 refcount mismatches, %5 orphans")
                .arg(d.in_progress_operations.size())
                .arg(d.staging_snapshots.size())
                .arg(d.stale_temp_files)
                .arg(d.ref_count_mismatches)
                .arg(d.orphan_disk_chunks.size()));
    } else if (!d.missing_referenced_chunks.empty()) {
        recovery_status_->setText(
            QString("WARNING: %1 missing referenced chunk(s) on disk")
                .arg(d.missing_referenced_chunks.size()));
    } else {
        recovery_status_->setText(QStringLiteral("Status: Clean (no interrupted transactions or orphan chunks)"));
    }
}

void IntegrityPage::updateVaultVerification(const VaultVerificationReport& report) {
    status_summary_->setText(
        QString("Vault verification %1: %2 snapshot(s), %3 file(s), %4 unique chunk(s), %5 issue(s) (%6 ms)")
            .arg(report.passed ? QStringLiteral("PASSED") : QStringLiteral("FAILED"))
            .arg(report.snapshots_checked)
            .arg(report.total_files_checked)
            .arg(report.total_unique_chunks_checked)
            .arg(report.total_issues)
            .arg(report.duration_ms));

    std::vector<IntegrityIssue> all_issues;
    for (const auto& sr : report.snapshot_reports) {
        all_issues.insert(all_issues.end(), sr.issues.begin(), sr.issues.end());
    }

    issues_table_->setRowCount(static_cast<int>(all_issues.size()));
    for (int i = 0; i < static_cast<int>(all_issues.size()); ++i) {
        const auto& iss = all_issues[static_cast<std::size_t>(i)];
        issues_table_->setItem(i, 0, new QTableWidgetItem(QString("#%1").arg(iss.snapshot_id)));
        issues_table_->setItem(i, 1, new QTableWidgetItem(QString::fromStdString(iss.relative_path)));
        issues_table_->setItem(i, 2, new QTableWidgetItem(QString::fromStdString(iss.chunk_hex)));
        issues_table_->setItem(i, 3, new QTableWidgetItem(QString::fromUtf8(error_code_name(iss.error_code).data())));
        issues_table_->setItem(i, 4, new QTableWidgetItem(QString::fromStdString(iss.detail)));
    }
}

void IntegrityPage::updateSingleVerification(const VerificationReport& report) {
    status_summary_->setText(
        QString("Snapshot #%1 verification %2: %3 file(s), %4 chunk(s), %5 issue(s) (%6 ms)")
            .arg(report.snapshot_id)
            .arg(report.passed ? QStringLiteral("PASSED") : QStringLiteral("FAILED"))
            .arg(report.files_checked)
            .arg(report.chunks_checked)
            .arg(report.issues.size())
            .arg(report.duration_ms));

    issues_table_->setRowCount(static_cast<int>(report.issues.size()));
    for (int i = 0; i < static_cast<int>(report.issues.size()); ++i) {
        const auto& iss = report.issues[static_cast<std::size_t>(i)];
        issues_table_->setItem(i, 0, new QTableWidgetItem(QString("#%1").arg(iss.snapshot_id)));
        issues_table_->setItem(i, 1, new QTableWidgetItem(QString::fromStdString(iss.relative_path)));
        issues_table_->setItem(i, 2, new QTableWidgetItem(QString::fromStdString(iss.chunk_hex)));
        issues_table_->setItem(i, 3, new QTableWidgetItem(QString::fromUtf8(error_code_name(iss.error_code).data())));
        issues_table_->setItem(i, 4, new QTableWidgetItem(QString::fromStdString(iss.detail)));
    }
}

void IntegrityPage::updateRecoveryReport(const RecoveryReport& report) {
    QString text;
    if (report.actions.empty()) {
        text = QStringLiteral("No recovery actions needed; vault metadata and CAS store are consistent.");
    } else {
        for (const auto& a : report.actions) {
            text += QString::fromStdString(a) + QStringLiteral("\n");
        }
    }
    recovery_log_->setPlainText(text);
}

}  // namespace chronovault::desktop
