#include "chronovault/desktop/pages/AllPages.hpp"

#include "chronovault/desktop/FormatUtils.hpp"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace chronovault::desktop {

SourcesPage::SourcesPage(VaultController* controller, QWidget* parent)
    : QWidget(parent), controller_(controller) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(20, 16, 20, 16);
    root->setSpacing(12);

    auto* header = new QHBoxLayout();
    auto* title = new QLabel(QStringLiteral("Source Directories"), this);
    title->setProperty("role", "sectionTitle");
    header->addWidget(title);
    header->addStretch();

    btn_add_ = new QPushButton(QStringLiteral("Add Directory..."), this);
    btn_exclusions_ = new QPushButton(QStringLiteral("Exclusions..."), this);
    btn_remove_ = new QPushButton(QStringLiteral("Remove"), this);
    btn_scan_ = new QPushButton(QStringLiteral("Scan Changes"), this);
    btn_snapshot_ = new QPushButton(QStringLiteral("Create Snapshot..."), this);
    btn_snapshot_->setProperty("accent", "primary");

    connect(btn_add_, &QPushButton::clicked, this, &SourcesPage::onAddSource);
    connect(btn_exclusions_, &QPushButton::clicked, this, &SourcesPage::onEditExclusions);
    connect(btn_remove_, &QPushButton::clicked, this, &SourcesPage::onRemoveSource);
    connect(btn_scan_, &QPushButton::clicked, this, &SourcesPage::onScanSelected);
    connect(btn_snapshot_, &QPushButton::clicked, this, &SourcesPage::onSnapshotSelected);

    header->addWidget(btn_add_);
    header->addWidget(btn_exclusions_);
    header->addWidget(btn_remove_);
    header->addWidget(btn_scan_);
    header->addWidget(btn_snapshot_);
    root->addLayout(header);

    sources_table_ = new QTableWidget(0, 5, this);
    sources_table_->setHorizontalHeaderLabels({
        QStringLiteral("ID"), QStringLiteral("Directory Path"),
        QStringLiteral("Exclusions"), QStringLiteral("Ignore Hidden"), QStringLiteral("Last Scan")
    });
    sources_table_->setAlternatingRowColors(true);
    sources_table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    sources_table_->setSelectionMode(QAbstractItemView::SingleSelection);
    sources_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    sources_table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    sources_table_->verticalHeader()->setVisible(false);
    root->addWidget(sources_table_, 2);

    auto* lbl_out = new QLabel(QStringLiteral("SCAN & SNAPSHOT OUTPUT"), this);
    lbl_out->setProperty("role", "panelHeader");
    root->addWidget(lbl_out);

    scan_output_ = new QPlainTextEdit(this);
    scan_output_->setReadOnly(true);
    scan_output_->setPlaceholderText(QStringLiteral("Select a source directory and run Scan Changes or Create Snapshot."));
    root->addWidget(scan_output_, 1);
}

qint64 SourcesPage::selectedSourceId() const {
    const auto ranges = sources_table_->selectedRanges();
    if (ranges.isEmpty()) return -1;
    const int row = ranges.first().topRow();
    if (row < 0 || static_cast<std::size_t>(row) >= current_sources_.size()) return -1;
    return current_sources_[static_cast<std::size_t>(row)].id;
}

void SourcesPage::updateStatus(const VaultStatusInfo& status) {
    current_sources_ = status.sources;
    sources_table_->setRowCount(static_cast<int>(current_sources_.size()));
    for (int i = 0; i < static_cast<int>(current_sources_.size()); ++i) {
        const auto& s = current_sources_[static_cast<std::size_t>(i)];
        QStringList ex_list;
        for (const auto& p : s.exclusions) ex_list << QString::fromStdString(p);
        sources_table_->setItem(i, 0, new QTableWidgetItem(QString::number(s.id)));
        sources_table_->setItem(i, 1, new QTableWidgetItem(QString::fromStdString(s.root_path)));
        sources_table_->setItem(i, 2, new QTableWidgetItem(ex_list.isEmpty() ? QStringLiteral("(none)") : ex_list.join(QStringLiteral(", "))));
        sources_table_->setItem(i, 3, new QTableWidgetItem(s.ignore_hidden ? QStringLiteral("Yes") : QStringLiteral("No")));
        sources_table_->setItem(i, 4, new QTableWidgetItem(s.last_scan_at ? format_timestamp_ns(*s.last_scan_at) : QStringLiteral("Never")));
    }
    if (!current_sources_.empty() && sources_table_->selectedRanges().isEmpty()) {
        sources_table_->selectRow(0);
    }
}

void SourcesPage::onAddSource() {
    if (!controller_->hasOpenVault()) {
        QMessageBox::information(this, QStringLiteral("No Vault Open"), QStringLiteral("Open or initialize a vault first."));
        return;
    }
    const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Select Directory to Protect"));
    if (dir.isEmpty()) return;
    controller_->addSource(dir, {QStringLiteral("*.tmp"), QStringLiteral(".git/")}, false);
}

void SourcesPage::onRemoveSource() {
    const qint64 sid = selectedSourceId();
    if (sid < 0) return;
    const auto ans = QMessageBox::question(
        this,
        QStringLiteral("Remove Source"),
        QString("Unregister source #%1? Existing committed snapshots remain preserved in the vault.").arg(sid));
    if (ans == QMessageBox::Yes) {
        controller_->removeSource(sid);
    }
}

void SourcesPage::onEditExclusions() {
    const qint64 sid = selectedSourceId();
    if (sid < 0) return;

    const db::SourceRecord* found = nullptr;
    for (const auto& s : current_sources_) {
        if (s.id == sid) { found = &s; break; }
    }
    if (!found) return;

    QDialog dlg(this);
    dlg.setWindowTitle(QString("Exclusion Rules — Source #%1").arg(sid));
    auto* lay = new QVBoxLayout(&dlg);
    lay->addWidget(new QLabel(QStringLiteral("Glob patterns (one per line, e.g. *.log, build/, node_modules/):"), &dlg));
    auto* edit = new QPlainTextEdit(&dlg);
    QStringList lines;
    for (const auto& ex : found->exclusions) lines << QString::fromStdString(ex);
    edit->setPlainText(lines.join(QStringLiteral("\n")));
    lay->addWidget(edit);

    auto* chk_hidden = new QCheckBox(QStringLiteral("Ignore hidden files and directories (leading '.')"), &dlg);
    chk_hidden->setChecked(found->ignore_hidden);
    lay->addWidget(chk_hidden);

    auto* btns = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(btns, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(btns, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    lay->addWidget(btns);

    if (dlg.exec() == QDialog::Accepted) {
        const auto raw = edit->toPlainText().split(QChar('\n'), Qt::SkipEmptyParts);
        QStringList cleaned;
        for (const auto& line : raw) {
            const QString t = line.trimmed();
            if (!t.isEmpty()) cleaned << t;
        }
        controller_->updateSourceExclusions(sid, cleaned, chk_hidden->isChecked());
    }
}

void SourcesPage::onScanSelected() {
    const qint64 sid = selectedSourceId();
    if (sid < 0) return;
    controller_->scanSource(sid);
}

void SourcesPage::onSnapshotSelected() {
    const qint64 sid = selectedSourceId();
    if (sid < 0) return;
    bool ok = false;
    const QString name = QInputDialog::getText(
        this,
        QStringLiteral("Create Snapshot"),
        QStringLiteral("Snapshot name (optional):"),
        QLineEdit::Normal,
        QString(),
        &ok);
    if (!ok) return;
    controller_->createSnapshot(sid, name.trimmed(), false);
}

void SourcesPage::updateScanResult(qint64 sourceId, const ScanResult& result) {
    QString text = QString("Scan of source #%1 (%2) completed in %3 ms:\n"
                           "  Files: %4  |  Directories: %5  |  Symlinks: %6\n"
                           "  Changed/New: %7  |  Unchanged: %8  |  Deleted since last snapshot: %9\n"
                           "  Total Logical Size: %10  |  Warnings: %11\n")
                       .arg(sourceId)
                       .arg(QString::fromUtf8(result.root_path.generic_u8string().data()))
                       .arg(result.stats.duration_ms)
                       .arg(result.stats.files_scanned)
                       .arg(result.stats.dirs_scanned)
                       .arg(result.stats.symlinks_scanned)
                       .arg(result.stats.changed_or_new_files)
                       .arg(result.stats.unchanged_files)
                       .arg(result.stats.deleted_files)
                       .arg(format_bytes_qt(result.stats.total_bytes))
                       .arg(result.stats.warnings_count);
    for (const auto& w : result.warnings) {
        text += QString("  [WARN] %1: %2\n")
                    .arg(QString::fromStdString(w.path))
                    .arg(QString::fromStdString(w.message));
    }
    scan_output_->setPlainText(text);
}

void SourcesPage::updateSnapshotCreated(const SnapshotSummary& summary) {
    const QString text = QString("Snapshot #%1 (%2) committed in %3 ms:\n"
                                 "  Files: %4 (reused unchanged: %5)\n"
                                 "  Logical: %6  |  Stored New: %7  |  Dedup Saved: %8\n"
                                 "  Merkle Root: %9\n")
                             .arg(summary.snapshot.id)
                             .arg(QString::fromStdString(summary.snapshot.name))
                             .arg(summary.duration_ms)
                             .arg(summary.snapshot.total_files)
                             .arg(summary.reused_unchanged_files)
                             .arg(format_bytes_qt(summary.snapshot.logical_bytes))
                             .arg(format_bytes_qt(summary.snapshot.unique_bytes))
                             .arg(format_bytes_qt(summary.dedup_stats.deduplicated_bytes))
                             .arg(summary.snapshot.merkle_root
                                      ? QString::fromStdString(digest_to_hex(*summary.snapshot.merkle_root))
                                      : QStringLiteral("-"));
    scan_output_->setPlainText(text);
}

}  // namespace chronovault::desktop
