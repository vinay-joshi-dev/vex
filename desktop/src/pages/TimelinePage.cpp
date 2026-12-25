#include "chronovault/desktop/pages/AllPages.hpp"

#include "chronovault/desktop/FormatUtils.hpp"
#include "chronovault/desktop/widgets/EngineeringWidgets.hpp"

#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace chronovault::desktop {

TimelinePage::TimelinePage(VaultController* controller, QWidget* parent)
    : QWidget(parent), controller_(controller) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(20, 16, 20, 16);
    root->setSpacing(12);

    auto* header = new QHBoxLayout();
    auto* title = new QLabel(QStringLiteral("Snapshot Timeline & Comparison"), this);
    title->setProperty("role", "sectionTitle");
    header->addWidget(title);
    header->addStretch();

    btn_inspect_ = new QPushButton(QStringLiteral("Open Selected in Explorer"), this);
    btn_delete_ = new QPushButton(QStringLiteral("Delete Selected Snapshot"), this);
    btn_delete_->setProperty("accent", "danger");
    connect(btn_inspect_, &QPushButton::clicked, this, [this]() {
        if (selected_id_ > 0) emit inspectSnapshotRequested(selected_id_);
    });
    connect(btn_delete_, &QPushButton::clicked, this, [this]() {
        if (selected_id_ <= 0) return;
        const auto ans = QMessageBox::warning(
            this,
            QStringLiteral("Delete Snapshot"),
            QString("Delete committed snapshot #%1? Unreferenced chunks can then be reclaimed with Garbage Collection.").arg(selected_id_),
            QMessageBox::Yes | QMessageBox::Cancel);
        if (ans == QMessageBox::Yes) {
            controller_->deleteSnapshot(selected_id_);
        }
    });
    header->addWidget(btn_inspect_);
    header->addWidget(btn_delete_);
    root->addLayout(header);

    timeline_ = new TimelineWidget(this);
    connect(timeline_, &TimelineWidget::snapshotSelected, this, [this](qint64 id) {
        selected_id_ = id;
    });
    root->addWidget(timeline_);

    auto* cmp_row = new QHBoxLayout();
    cmp_row->addWidget(new QLabel(QStringLiteral("Compare Snapshot A:"), this));
    combo_a_ = new QComboBox(this);
    combo_a_->setMinimumWidth(200);
    cmp_row->addWidget(combo_a_);
    cmp_row->addWidget(new QLabel(QStringLiteral("vs Snapshot B:"), this));
    combo_b_ = new QComboBox(this);
    combo_b_->setMinimumWidth(200);
    cmp_row->addWidget(combo_b_);

    btn_compare_ = new QPushButton(QStringLiteral("Compare"), this);
    btn_compare_->setProperty("accent", "primary");
    connect(btn_compare_, &QPushButton::clicked, this, [this]() {
        const qint64 a = combo_a_->currentData().toLongLong();
        const qint64 b = combo_b_->currentData().toLongLong();
        if (a > 0 && b > 0) {
            controller_->compareSnapshots(a, b);
        }
    });
    cmp_row->addWidget(btn_compare_);
    cmp_row->addStretch();
    root->addLayout(cmp_row);

    diff_summary_ = new QLabel(QStringLiteral("Select two snapshots and click Compare."), this);
    diff_summary_->setProperty("role", "muted");
    root->addWidget(diff_summary_);

    diff_table_ = new QTableWidget(0, 4, this);
    diff_table_->setHorizontalHeaderLabels({
        QStringLiteral("Change"), QStringLiteral("Relative Path"),
        QStringLiteral("Old Size"), QStringLiteral("New Size")
    });
    diff_table_->setAlternatingRowColors(true);
    diff_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    diff_table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    diff_table_->verticalHeader()->setVisible(false);
    root->addWidget(diff_table_, 1);
}

void TimelinePage::updateStatus(const VaultStatusInfo& status) {
    timeline_->setSnapshots(status.snapshots);
    combo_a_->clear();
    combo_b_->clear();
    for (const auto& s : status.snapshots) {
        const QString label = QString("#%1 — %2").arg(s.id).arg(QString::fromStdString(s.name));
        combo_a_->addItem(label, static_cast<qlonglong>(s.id));
        combo_b_->addItem(label, static_cast<qlonglong>(s.id));
    }
    if (status.snapshots.size() >= 2) {
        combo_a_->setCurrentIndex(1);
        combo_b_->setCurrentIndex(0);
    }
    if (!status.snapshots.empty() && selected_id_ <= 0) {
        selected_id_ = status.snapshots.front().id;
        timeline_->setSelectedSnapshot(selected_id_);
    }
}

void TimelinePage::updateDiff(const SnapshotDiff& diff) {
    diff_summary_->setText(
        QString("Diff #%1 -> #%2: %3 added, %4 modified, %5 removed, %6 unchanged")
            .arg(diff.snapshot_a)
            .arg(diff.snapshot_b)
            .arg(diff.added.size())
            .arg(diff.modified.size())
            .arg(diff.removed.size())
            .arg(diff.unchanged_count));

    const int total = static_cast<int>(diff.added.size() + diff.modified.size() + diff.removed.size());
    diff_table_->setRowCount(total);
    int r = 0;
    auto push_rows = [&](const std::vector<DiffEntry>& vec, const QString& tag, const QColor& col) {
        for (const auto& e : vec) {
            auto* c0 = new QTableWidgetItem(tag);
            c0->setForeground(col);
            diff_table_->setItem(r, 0, c0);
            diff_table_->setItem(r, 1, new QTableWidgetItem(QString::fromStdString(e.relative_path)));
            diff_table_->setItem(r, 2, new QTableWidgetItem(format_bytes_qt(e.old_size)));
            diff_table_->setItem(r, 3, new QTableWidgetItem(format_bytes_qt(e.new_size)));
            ++r;
        }
    };
    push_rows(diff.added, QStringLiteral("ADDED"), QColor("#4ADE80"));
    push_rows(diff.modified, QStringLiteral("MODIFIED"), QColor("#FBBF24"));
    push_rows(diff.removed, QStringLiteral("REMOVED"), QColor("#F87171"));
}

}  // namespace chronovault::desktop
