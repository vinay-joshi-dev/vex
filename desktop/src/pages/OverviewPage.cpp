#include "chronovault/desktop/pages/AllPages.hpp"

#include "chronovault/desktop/FormatUtils.hpp"
#include "chronovault/desktop/widgets/EngineeringWidgets.hpp"

#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace chronovault::desktop {

OverviewPage::OverviewPage(VaultController* controller, QWidget* parent)
    : QWidget(parent), controller_(controller) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(20, 16, 20, 16);
    root->setSpacing(14);

    auto* header_row = new QHBoxLayout();
    auto* title = new QLabel(QStringLiteral("Operational Overview"), this);
    title->setProperty("role", "sectionTitle");
    header_row->addWidget(title);
    header_row->addStretch();

    auto* btn_verify = new QPushButton(QStringLiteral("Run Integrity Check"), this);
    auto* btn_refresh = new QPushButton(QStringLiteral("Refresh"), this);
    connect(btn_verify, &QPushButton::clicked, this, [this]() {
        if (controller_->hasOpenVault()) {
            controller_->verifyVault(true);
            emit navigateToIntegrityRequested();
        }
    });
    connect(btn_refresh, &QPushButton::clicked, controller_, &VaultController::refreshStatus);
    header_row->addWidget(btn_verify);
    header_row->addWidget(btn_refresh);
    root->addLayout(header_row);

    recovery_banner_ = new QFrame(this);
    recovery_banner_->setProperty("surface", "banner_warn");
    recovery_banner_->setVisible(false);
    auto* ban_lay = new QHBoxLayout(recovery_banner_);
    ban_lay->setContentsMargins(12, 8, 12, 8);
    recovery_label_ = new QLabel(this);
    auto* btn_recover_now = new QPushButton(QStringLiteral("Open Integrity & Recovery"), this);
    connect(btn_recover_now, &QPushButton::clicked, this, &OverviewPage::navigateToIntegrityRequested);
    ban_lay->addWidget(recovery_label_, 1);
    ban_lay->addWidget(btn_recover_now);
    root->addWidget(recovery_banner_);

    empty_state_ = new QLabel(
        QStringLiteral("No vault is currently open.\nOpen an existing ChronoVault directory or initialize a new local vault."),
        this);
    empty_state_->setAlignment(Qt::AlignCenter);
    empty_state_->setProperty("role", "muted");

    auto* empty_panel = new QFrame(this);
    empty_panel->setProperty("surface", "panel");
    auto* empty_lay = new QVBoxLayout(empty_panel);
    empty_lay->setContentsMargins(24, 36, 24, 36);
    empty_lay->setSpacing(12);
    empty_lay->addWidget(empty_state_);
    auto* empty_btns = new QHBoxLayout();
    empty_btns->addStretch();
    auto* btn_open = new QPushButton(QStringLiteral("Open Existing Vault"), empty_panel);
    auto* btn_new = new QPushButton(QStringLiteral("Initialize New Vault"), empty_panel);
    btn_new->setProperty("accent", "primary");
    connect(btn_open, &QPushButton::clicked, this, &OverviewPage::openVaultRequested);
    connect(btn_new, &QPushButton::clicked, this, &OverviewPage::newVaultRequested);
    empty_btns->addWidget(btn_open);
    empty_btns->addWidget(btn_new);
    empty_btns->addStretch();
    empty_lay->addLayout(empty_btns);

    content_root_ = new QWidget(this);
    auto* content_lay = new QVBoxLayout(content_root_);
    content_lay->setContentsMargins(0, 0, 0, 0);
    content_lay->setSpacing(14);

    auto* grid = new QGridLayout();
    grid->setSpacing(10);
    tile_physical_ = new MetricTile(QStringLiteral("PHYSICAL STORAGE"), QStringLiteral("0 B"), content_root_);
    tile_logical_ = new MetricTile(QStringLiteral("LOGICAL DATA"), QStringLiteral("0 B"), content_root_);
    tile_dedup_ = new MetricTile(QStringLiteral("DEDUP & COMPRESSION SAVED"), QStringLiteral("0 B"), content_root_);
    tile_snapshots_ = new MetricTile(QStringLiteral("COMMITTED SNAPSHOTS"), QStringLiteral("0"), content_root_);
    tile_chunks_ = new MetricTile(QStringLiteral("UNIQUE CHUNKS"), QStringLiteral("0"), content_root_);
    tile_integrity_ = new MetricTile(QStringLiteral("JOURNAL / RECOVERY STATE"), QStringLiteral("CLEAN"), content_root_);

    grid->addWidget(tile_physical_, 0, 0);
    grid->addWidget(tile_logical_, 0, 1);
    grid->addWidget(tile_dedup_, 0, 2);
    grid->addWidget(tile_snapshots_, 1, 0);
    grid->addWidget(tile_chunks_, 1, 1);
    grid->addWidget(tile_integrity_, 1, 2);
    content_lay->addLayout(grid);

    auto* lbl_snaps = new QLabel(QStringLiteral("RECENT SNAPSHOTS"), content_root_);
    lbl_snaps->setProperty("role", "panelHeader");
    content_lay->addWidget(lbl_snaps);

    recent_snapshots_table_ = new QTableWidget(0, 6, content_root_);
    recent_snapshots_table_->setHorizontalHeaderLabels({
        QStringLiteral("ID"), QStringLiteral("Name"), QStringLiteral("Files"),
        QStringLiteral("Logical Size"), QStringLiteral("New Stored"), QStringLiteral("Created")
    });
    recent_snapshots_table_->setAlternatingRowColors(true);
    recent_snapshots_table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    recent_snapshots_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    recent_snapshots_table_->horizontalHeader()->setStretchLastSection(true);
    recent_snapshots_table_->verticalHeader()->setVisible(false);
    content_lay->addWidget(recent_snapshots_table_, 1);

    auto* lbl_journal = new QLabel(QStringLiteral("OPERATION JOURNAL"), content_root_);
    lbl_journal->setProperty("role", "panelHeader");
    content_lay->addWidget(lbl_journal);

    journal_table_ = new QTableWidget(0, 5, content_root_);
    journal_table_->setHorizontalHeaderLabels({
        QStringLiteral("Op ID"), QStringLiteral("Operation"), QStringLiteral("Status"),
        QStringLiteral("Snapshot"), QStringLiteral("Started")
    });
    journal_table_->setAlternatingRowColors(true);
    journal_table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    journal_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    journal_table_->horizontalHeader()->setStretchLastSection(true);
    journal_table_->verticalHeader()->setVisible(false);
    content_lay->addWidget(journal_table_, 1);

    root->addWidget(empty_panel);
    root->addWidget(content_root_, 1);

    empty_panel->setObjectName(QStringLiteral("OverviewEmptyPanel"));
    clearVault();
}

void OverviewPage::clearVault() {
    if (auto* p = findChild<QFrame*>(QStringLiteral("OverviewEmptyPanel"))) {
        p->setVisible(true);
    }
    content_root_->setVisible(false);
    recovery_banner_->setVisible(false);
}

void OverviewPage::updateStatus(const VaultStatusInfo& status) {
    if (auto* p = findChild<QFrame*>(QStringLiteral("OverviewEmptyPanel"))) {
        p->setVisible(false);
    }
    content_root_->setVisible(true);

    const auto& st = status.storage_stats;
    const std::uint64_t saved =
        st.total_logical_bytes > st.physical_bytes ? (st.total_logical_bytes - st.physical_bytes) : 0ULL;
    const double ratio = st.physical_bytes > 0
                             ? static_cast<double>(st.total_logical_bytes) / static_cast<double>(st.physical_bytes)
                             : 1.0;

    tile_physical_->setValue(format_bytes_qt(st.physical_bytes));
    tile_logical_->setValue(format_bytes_qt(st.total_logical_bytes));
    tile_dedup_->setValue(
        format_bytes_qt(saved),
        QString("Effective ratio: %1x").arg(ratio, 0, 'f', 2));
    tile_snapshots_->setValue(
        QString::number(st.total_snapshots),
        QString("%1 source(s)").arg(status.sources.size()));
    tile_chunks_->setValue(
        QString::number(st.unique_chunks),
        QString("%1 unreferenced").arg(st.unreferenced_chunks));

    const bool needs_rec = status.recovery_diagnosis.needs_recovery();
    tile_integrity_->setValue(
        needs_rec ? QStringLiteral("RECOVERY NEEDED") : QStringLiteral("CLEAN"),
        status.settings.encrypted
            ? (status.unlocked ? QStringLiteral("Encrypted (Unlocked)") : QStringLiteral("Encrypted (Locked)"))
            : QStringLiteral("Unencrypted"));

    if (needs_rec) {
        recovery_label_->setText(
            QString("Interrupted operation detected (%1 in-progress journal, %2 staging snapshots, %3 stale temp files).")
                .arg(status.recovery_diagnosis.in_progress_operations.size())
                .arg(status.recovery_diagnosis.staging_snapshots.size())
                .arg(status.recovery_diagnosis.stale_temp_files));
        recovery_banner_->setVisible(true);
    } else {
        recovery_banner_->setVisible(false);
    }

    const int snap_rows = std::min<int>(static_cast<int>(status.snapshots.size()), 12);
    recent_snapshots_table_->setRowCount(snap_rows);
    for (int i = 0; i < snap_rows; ++i) {
        const auto& s = status.snapshots[static_cast<std::size_t>(i)];
        recent_snapshots_table_->setItem(i, 0, new QTableWidgetItem(QString("#%1").arg(s.id)));
        recent_snapshots_table_->setItem(i, 1, new QTableWidgetItem(QString::fromStdString(s.name)));
        recent_snapshots_table_->setItem(i, 2, new QTableWidgetItem(QString::number(s.total_files)));
        recent_snapshots_table_->setItem(i, 3, new QTableWidgetItem(format_bytes_qt(s.logical_bytes)));
        recent_snapshots_table_->setItem(i, 4, new QTableWidgetItem(format_bytes_qt(s.unique_bytes)));
        recent_snapshots_table_->setItem(i, 5, new QTableWidgetItem(format_timestamp_ns(s.created_at)));
    }
    recent_snapshots_table_->resizeColumnsToContents();

    const int j_rows = std::min<int>(static_cast<int>(status.recent_journal.size()), 12);
    journal_table_->setRowCount(j_rows);
    for (int i = 0; i < j_rows; ++i) {
        const auto& j = status.recent_journal[static_cast<std::size_t>(i)];
        const QString status_txt = j.status == db::JournalStatus::Committed
                                       ? QStringLiteral("COMMITTED")
                                       : (j.status == db::JournalStatus::RolledBack
                                              ? QStringLiteral("ROLLED_BACK")
                                              : QStringLiteral("IN_PROGRESS"));
        journal_table_->setItem(i, 0, new QTableWidgetItem(QString("#%1").arg(j.id)));
        journal_table_->setItem(i, 1, new QTableWidgetItem(QString::fromStdString(j.op_type)));
        journal_table_->setItem(i, 2, new QTableWidgetItem(status_txt));
        journal_table_->setItem(
            i, 3, new QTableWidgetItem(j.target_snapshot_id ? QString("#%1").arg(*j.target_snapshot_id) : QStringLiteral("-")));
        journal_table_->setItem(i, 4, new QTableWidgetItem(format_timestamp_ns(j.started_at)));
    }
    journal_table_->resizeColumnsToContents();
}

}  // namespace chronovault::desktop
