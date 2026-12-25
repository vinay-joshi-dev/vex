#include "chronovault/desktop/pages/AllPages.hpp"

#include "chronovault/desktop/FormatUtils.hpp"
#include "chronovault/desktop/models/VaultModels.hpp"

#include <QComboBox>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSplitter>
#include <QTableView>
#include <QTreeView>
#include <QVBoxLayout>

namespace chronovault::desktop {

ExplorerPage::ExplorerPage(VaultController* controller, QWidget* parent)
    : QWidget(parent), controller_(controller) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(20, 16, 20, 16);
    root->setSpacing(12);

    auto* top = new QHBoxLayout();
    auto* title = new QLabel(QStringLiteral("Snapshot Explorer"), this);
    title->setProperty("role", "sectionTitle");
    top->addWidget(title);
    top->addStretch();
    top->addWidget(new QLabel(QStringLiteral("Snapshot:"), this));
    snap_combo_ = new QComboBox(this);
    snap_combo_->setMinimumWidth(260);
    connect(snap_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (idx >= 0) {
            const qint64 sid = snap_combo_->itemData(idx).toLongLong();
            if (sid > 0) controller_->inspectSnapshot(sid);
        }
    });
    top->addWidget(snap_combo_);
    root->addLayout(top);

    auto* splitter = new QSplitter(Qt::Horizontal, this);

    tree_model_ = new SnapshotTreeModel(this);
    tree_view_ = new QTreeView(splitter);
    tree_view_->setModel(tree_model_);
    tree_view_->setAlternatingRowColors(true);
    tree_view_->setUniformRowHeights(true);
    tree_view_->header()->setSectionResizeMode(0, QHeaderView::Stretch);

    auto* inspector_panel = new QFrame(splitter);
    inspector_panel->setProperty("surface", "panel");
    auto* insp_lay = new QVBoxLayout(inspector_panel);
    insp_lay->setContentsMargins(14, 12, 14, 12);
    insp_lay->setSpacing(10);

    auto* lbl_meta = new QLabel(QStringLiteral("ENTRY METADATA"), inspector_panel);
    lbl_meta->setProperty("role", "panelHeader");
    insp_lay->addWidget(lbl_meta);

    auto* form = new QFormLayout();
    form->setSpacing(6);
    meta_path_ = new QLabel(QStringLiteral("-"), inspector_panel);
    meta_path_->setWordWrap(true);
    meta_type_ = new QLabel(QStringLiteral("-"), inspector_panel);
    meta_size_ = new QLabel(QStringLiteral("-"), inspector_panel);
    meta_mtime_ = new QLabel(QStringLiteral("-"), inspector_panel);
    meta_merkle_ = new QLabel(QStringLiteral("-"), inspector_panel);
    meta_merkle_->setProperty("role", "mono");
    meta_merkle_->setWordWrap(true);
    meta_merkle_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    form->addRow(QStringLiteral("Path:"), meta_path_);
    form->addRow(QStringLiteral("Type:"), meta_type_);
    form->addRow(QStringLiteral("Size:"), meta_size_);
    form->addRow(QStringLiteral("Modified:"), meta_mtime_);
    form->addRow(QStringLiteral("Merkle:"), meta_merkle_);
    insp_lay->addLayout(form);

    btn_restore_selected_ = new QPushButton(QStringLiteral("Restore Selected Entry..."), inspector_panel);
    btn_restore_selected_->setEnabled(false);
    connect(btn_restore_selected_, &QPushButton::clicked, this, [this]() {
        const qint64 sid = snap_combo_->currentData().toLongLong();
        if (sid > 0 && !selected_rel_path_.isEmpty()) {
            emit restoreRequested(sid, selected_rel_path_);
        }
    });
    insp_lay->addWidget(btn_restore_selected_);

    auto* lbl_hist = new QLabel(QStringLiteral("HISTORICAL VERSIONS"), inspector_panel);
    lbl_hist->setProperty("role", "panelHeader");
    insp_lay->addWidget(lbl_hist);

    versions_model_ = new FileVersionsModel(this);
    versions_table_ = new QTableView(inspector_panel);
    versions_table_->setModel(versions_model_);
    versions_table_->setAlternatingRowColors(true);
    versions_table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    versions_table_->horizontalHeader()->setStretchLastSection(true);
    versions_table_->verticalHeader()->setVisible(false);
    connect(versions_table_, &QTableView::doubleClicked, this, [this](const QModelIndex& idx) {
        if (const auto v = versions_model_->versionAt(idx.row()); v.has_value() && !selected_rel_path_.isEmpty()) {
            emit restoreRequested(v->snapshot_id, selected_rel_path_);
        }
    });
    insp_lay->addWidget(versions_table_, 1);

    splitter->addWidget(tree_view_);
    splitter->addWidget(inspector_panel);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 2);
    root->addWidget(splitter, 1);

    connect(tree_view_->selectionModel(), &QItemSelectionModel::currentChanged,
            this, [this](const QModelIndex& current, const QModelIndex&) {
                const auto entry = tree_model_->entryAt(current);
                if (!entry.has_value()) {
                    selected_rel_path_.clear();
                    btn_restore_selected_->setEnabled(false);
                    return;
                }
                selected_rel_path_ = QString::fromStdString(entry->relative_path);
                meta_path_->setText(selected_rel_path_);
                meta_type_->setText(entry->entry_type == 2 ? QStringLiteral("Directory")
                                                           : (entry->entry_type == 3 ? QStringLiteral("Symlink")
                                                                                     : QStringLiteral("Regular File")));
                meta_size_->setText(entry->entry_type == 2 ? QStringLiteral("-") : format_bytes_qt(entry->size_bytes));
                meta_mtime_->setText(format_timestamp_ns(entry->mtime_ns));
                meta_merkle_->setText(
                    entry->file_merkle
                        ? QString::fromStdString(digest_to_hex(*entry->file_merkle))
                        : QStringLiteral("-"));
                btn_restore_selected_->setEnabled(!selected_rel_path_.isEmpty());
                if (entry->entry_type == 1U) {
                    controller_->loadFileHistory(selected_rel_path_);
                } else {
                    versions_model_->setVersions({});
                }
            });
}

void ExplorerPage::updateStatus(const VaultStatusInfo& status) {
    const qint64 prev_id = snap_combo_->currentData().toLongLong();
    snap_combo_->blockSignals(true);
    snap_combo_->clear();
    for (const auto& s : status.snapshots) {
        snap_combo_->addItem(
            QString("#%1 — %2 (%3)").arg(s.id).arg(QString::fromStdString(s.name)).arg(format_timestamp_ns(s.created_at)),
            static_cast<qlonglong>(s.id));
    }
    int target_idx = snap_combo_->findData(prev_id);
    if (target_idx < 0 && snap_combo_->count() > 0) target_idx = 0;
    snap_combo_->setCurrentIndex(target_idx);
    snap_combo_->blockSignals(false);

    if (target_idx >= 0) {
        controller_->inspectSnapshot(snap_combo_->itemData(target_idx).toLongLong());
    } else {
        tree_model_->clear();
        versions_model_->setVersions({});
    }
}

void ExplorerPage::selectSnapshot(qint64 snapshotId) {
    const int idx = snap_combo_->findData(snapshotId);
    if (idx >= 0) {
        snap_combo_->setCurrentIndex(idx);
    }
}

void ExplorerPage::updateInspection(const SnapshotInspection& inspection) {
    tree_model_->setEntries(inspection.entries);
    tree_view_->expandToDepth(0);
}

void ExplorerPage::updateHistory(
    const QString& relPath,
    const std::vector<db::FileVersionRecord>& versions) {
    if (relPath == selected_rel_path_) {
        versions_model_->setVersions(versions);
    }
}

}  // namespace chronovault::desktop
