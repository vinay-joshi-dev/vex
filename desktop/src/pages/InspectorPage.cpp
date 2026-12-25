#include "chronovault/desktop/pages/AllPages.hpp"

#include "chronovault/desktop/FormatUtils.hpp"
#include "chronovault/desktop/models/VaultModels.hpp"
#include "chronovault/desktop/widgets/EngineeringWidgets.hpp"

#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTableView>
#include <QVBoxLayout>

namespace chronovault::desktop {

InspectorPage::InspectorPage(VaultController* controller, QWidget* parent)
    : QWidget(parent), controller_(controller) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(20, 16, 20, 16);
    root->setSpacing(12);

    auto* header = new QHBoxLayout();
    auto* title = new QLabel(QStringLiteral("Storage & Deduplication Inspector"), this);
    title->setProperty("role", "sectionTitle");
    header->addWidget(title);
    header->addStretch();

    btn_refresh_ = new QPushButton(QStringLiteral("Load Chunk Inventory"), this);
    btn_gc_ = new QPushButton(QStringLiteral("Run Garbage Collection"), this);
    btn_gc_->setProperty("accent", "primary");
    connect(btn_refresh_, &QPushButton::clicked, controller_, &VaultController::loadChunks);
    connect(btn_gc_, &QPushButton::clicked, this, [this]() {
        const auto ans = QMessageBox::question(
            this,
            QStringLiteral("Run Garbage Collection"),
            QStringLiteral("Reclaim all unreferenced chunks and orphan files from disk?"));
        if (ans == QMessageBox::Yes) {
            controller_->runGc();
        }
    });
    header->addWidget(btn_refresh_);
    header->addWidget(btn_gc_);
    root->addLayout(header);

    auto* metrics = new QGridLayout();
    metrics->setSpacing(10);
    tile_physical_ = new MetricTile(QStringLiteral("PHYSICAL ON DISK"), QStringLiteral("0 B"), this);
    tile_logical_ = new MetricTile(QStringLiteral("LOGICAL SNAPSHOT DATA"), QStringLiteral("0 B"), this);
    tile_saved_ = new MetricTile(QStringLiteral("DUPLICATE DATA AVOIDED"), QStringLiteral("0 B"), this);
    tile_ratio_ = new MetricTile(QStringLiteral("COMPRESSION RATIO"), QStringLiteral("1.00x"), this);
    tile_unreferenced_ = new MetricTile(QStringLiteral("UNREFERENCED CHUNKS"), QStringLiteral("0"), this);
    metrics->addWidget(tile_physical_, 0, 0);
    metrics->addWidget(tile_logical_, 0, 1);
    metrics->addWidget(tile_saved_, 0, 2);
    metrics->addWidget(tile_ratio_, 0, 3);
    metrics->addWidget(tile_unreferenced_, 0, 4);
    root->addLayout(metrics);

    auto* lbl_bar = new QLabel(QStringLiteral("STORAGE EFFICIENCY BREAKDOWN"), this);
    lbl_bar->setProperty("role", "panelHeader");
    root->addWidget(lbl_bar);
    storage_bar_ = new StorageBarWidget(this);
    root->addWidget(storage_bar_);

    auto* lbl_hist = new QLabel(QStringLiteral("CHUNK SIZE DISTRIBUTION (FASTCDC)"), this);
    lbl_hist->setProperty("role", "panelHeader");
    root->addWidget(lbl_hist);
    histogram_ = new ChunkHistogramWidget(this);
    root->addWidget(histogram_);

    auto* lbl_tbl = new QLabel(QStringLiteral("CONTENT-ADDRESSABLE CHUNK TABLE"), this);
    lbl_tbl->setProperty("role", "panelHeader");
    root->addWidget(lbl_tbl);

    chunk_model_ = new ChunkTableModel(this);
    chunk_table_ = new QTableView(this);
    chunk_table_->setModel(chunk_model_);
    chunk_table_->setAlternatingRowColors(true);
    chunk_table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    chunk_table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    chunk_table_->verticalHeader()->setVisible(false);
    root->addWidget(chunk_table_, 1);
}

void InspectorPage::updateStatus(const VaultStatusInfo& status) {
    const auto& s = status.storage_stats;
    const std::uint64_t dedup_saved =
        s.total_logical_bytes > s.chunk_raw_bytes ? (s.total_logical_bytes - s.chunk_raw_bytes) : 0ULL;
    const double comp_ratio = s.physical_bytes > 0
                                  ? static_cast<double>(s.chunk_raw_bytes) / static_cast<double>(s.physical_bytes)
                                  : 1.0;

    tile_physical_->setValue(format_bytes_qt(s.physical_bytes));
    tile_logical_->setValue(format_bytes_qt(s.total_logical_bytes));
    tile_saved_->setValue(format_bytes_qt(dedup_saved));
    tile_ratio_->setValue(QString("%1x").arg(comp_ratio, 0, 'f', 2));
    tile_unreferenced_->setValue(QString::number(s.unreferenced_chunks));

    storage_bar_->setMetrics(s.total_logical_bytes, s.chunk_raw_bytes, s.physical_bytes);
    if (controller_->hasOpenVault()) {
        controller_->loadChunks();
    }
}

void InspectorPage::updateChunks(const std::vector<db::ChunkRecord>& chunks) {
    histogram_->setChunks(chunks);
    chunk_model_->setChunks(chunks);
}

}  // namespace chronovault::desktop
