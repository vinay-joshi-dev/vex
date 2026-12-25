#pragma once

#include "chronovault/VaultService.hpp"
#include "chronovault/desktop/controllers/VaultController.hpp"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QTreeView;
class QTableView;

namespace chronovault::desktop {

class ChunkHistogramWidget;
class ChunkTableModel;
class FileVersionsModel;
class MetricTile;
class SnapshotTreeModel;
class StorageBarWidget;
class TimelineWidget;

class OverviewPage : public QWidget {
    Q_OBJECT

public:
    explicit OverviewPage(VaultController* controller, QWidget* parent = nullptr);
    void updateStatus(const VaultStatusInfo& status);
    void clearVault();

signals:
    void openVaultRequested();
    void newVaultRequested();
    void navigateToIntegrityRequested();
    void navigateToSnapshotsRequested();

private:
    VaultController* controller_{nullptr};
    QFrame* recovery_banner_{nullptr};
    QLabel* recovery_label_{nullptr};
    QLabel* empty_state_{nullptr};
    QWidget* content_root_{nullptr};
    MetricTile* tile_physical_{nullptr};
    MetricTile* tile_logical_{nullptr};
    MetricTile* tile_dedup_{nullptr};
    MetricTile* tile_snapshots_{nullptr};
    MetricTile* tile_chunks_{nullptr};
    MetricTile* tile_integrity_{nullptr};
    QTableWidget* recent_snapshots_table_{nullptr};
    QTableWidget* journal_table_{nullptr};
};

class SourcesPage : public QWidget {
    Q_OBJECT

public:
    explicit SourcesPage(VaultController* controller, QWidget* parent = nullptr);
    void updateStatus(const VaultStatusInfo& status);
    void updateScanResult(qint64 sourceId, const ScanResult& result);
    void updateSnapshotCreated(const SnapshotSummary& summary);

private slots:
    void onAddSource();
    void onRemoveSource();
    void onEditExclusions();
    void onScanSelected();
    void onSnapshotSelected();

private:
    [[nodiscard]] qint64 selectedSourceId() const;

    VaultController* controller_{nullptr};
    QTableWidget* sources_table_{nullptr};
    QPlainTextEdit* scan_output_{nullptr};
    QPushButton* btn_add_{nullptr};
    QPushButton* btn_remove_{nullptr};
    QPushButton* btn_exclusions_{nullptr};
    QPushButton* btn_scan_{nullptr};
    QPushButton* btn_snapshot_{nullptr};
    std::vector<db::SourceRecord> current_sources_;
};

class ExplorerPage : public QWidget {
    Q_OBJECT

public:
    explicit ExplorerPage(VaultController* controller, QWidget* parent = nullptr);
    void updateStatus(const VaultStatusInfo& status);
    void updateInspection(const SnapshotInspection& inspection);
    void updateHistory(const QString& relPath, const std::vector<db::FileVersionRecord>& versions);
    void selectSnapshot(qint64 snapshotId);

signals:
    void restoreRequested(qint64 snapshotId, const QString& relativePath);

private:
    VaultController* controller_{nullptr};
    QComboBox* snap_combo_{nullptr};
    QTreeView* tree_view_{nullptr};
    SnapshotTreeModel* tree_model_{nullptr};
    QLabel* meta_path_{nullptr};
    QLabel* meta_type_{nullptr};
    QLabel* meta_size_{nullptr};
    QLabel* meta_mtime_{nullptr};
    QLabel* meta_merkle_{nullptr};
    QTableView* versions_table_{nullptr};
    FileVersionsModel* versions_model_{nullptr};
    QPushButton* btn_restore_selected_{nullptr};
    QString selected_rel_path_;
};

class TimelinePage : public QWidget {
    Q_OBJECT

public:
    explicit TimelinePage(VaultController* controller, QWidget* parent = nullptr);
    void updateStatus(const VaultStatusInfo& status);
    void updateDiff(const SnapshotDiff& diff);

signals:
    void inspectSnapshotRequested(qint64 snapshotId);

private:
    VaultController* controller_{nullptr};
    TimelineWidget* timeline_{nullptr};
    QComboBox* combo_a_{nullptr};
    QComboBox* combo_b_{nullptr};
    QPushButton* btn_compare_{nullptr};
    QPushButton* btn_inspect_{nullptr};
    QPushButton* btn_delete_{nullptr};
    QTableWidget* diff_table_{nullptr};
    QLabel* diff_summary_{nullptr};
    qint64 selected_id_{-1};
};

class InspectorPage : public QWidget {
    Q_OBJECT

public:
    explicit InspectorPage(VaultController* controller, QWidget* parent = nullptr);
    void updateStatus(const VaultStatusInfo& status);
    void updateChunks(const std::vector<db::ChunkRecord>& chunks);

private:
    VaultController* controller_{nullptr};
    MetricTile* tile_physical_{nullptr};
    MetricTile* tile_logical_{nullptr};
    MetricTile* tile_saved_{nullptr};
    MetricTile* tile_ratio_{nullptr};
    MetricTile* tile_unreferenced_{nullptr};
    StorageBarWidget* storage_bar_{nullptr};
    ChunkHistogramWidget* histogram_{nullptr};
    QTableView* chunk_table_{nullptr};
    ChunkTableModel* chunk_model_{nullptr};
    QPushButton* btn_refresh_{nullptr};
    QPushButton* btn_gc_{nullptr};
};

class IntegrityPage : public QWidget {
    Q_OBJECT

public:
    explicit IntegrityPage(VaultController* controller, QWidget* parent = nullptr);
    void updateStatus(const VaultStatusInfo& status);
    void updateVaultVerification(const VaultVerificationReport& report);
    void updateSingleVerification(const VerificationReport& report);
    void updateRecoveryReport(const RecoveryReport& report);

private:
    VaultController* controller_{nullptr};
    QComboBox* snap_combo_{nullptr};
    QCheckBox* chk_deep_verify_{nullptr};
    QPushButton* btn_verify_all_{nullptr};
    QPushButton* btn_verify_one_{nullptr};
    QPushButton* btn_recover_{nullptr};
    QLabel* status_summary_{nullptr};
    QLabel* recovery_status_{nullptr};
    QTableWidget* issues_table_{nullptr};
    QPlainTextEdit* recovery_log_{nullptr};
};

class RestorePage : public QWidget {
    Q_OBJECT

public:
    explicit RestorePage(VaultController* controller, QWidget* parent = nullptr);
    void updateStatus(const VaultStatusInfo& status);
    void prefillTarget(qint64 snapshotId, const QString& relativePath);
    void onConflictsChecked(
        const RestoreOptions& options,
        const std::vector<RestoreConflict>& conflicts);
    void onRestoreCompleted(const RestoreReport& report);

private slots:
    void onBrowseDest();
    void onStartRestore();

private:
    VaultController* controller_{nullptr};
    QComboBox* snap_combo_{nullptr};
    QLineEdit* edit_target_path_{nullptr};
    QLineEdit* edit_dest_dir_{nullptr};
    QComboBox* combo_conflict_{nullptr};
    QCheckBox* chk_verify_{nullptr};
    QCheckBox* chk_strip_prefix_{nullptr};
    QPushButton* btn_restore_{nullptr};
    QPlainTextEdit* report_output_{nullptr};
};

class SettingsPage : public QWidget {
    Q_OBJECT

public:
    explicit SettingsPage(VaultController* controller, QWidget* parent = nullptr);
    void updateStatus(const VaultStatusInfo& status);
    void appendLog(const LogEntry& entry);

private slots:
    void onSaveSettings();
    void onUnlockVault();

private:
    VaultController* controller_{nullptr};
    QLabel* lbl_vault_path_{nullptr};
    QLabel* lbl_encryption_state_{nullptr};
    QLineEdit* edit_unlock_pw_{nullptr};
    QPushButton* btn_unlock_{nullptr};
    QSpinBox* spin_workers_{nullptr};
    QCheckBox* chk_compress_{nullptr};
    QSpinBox* spin_level_{nullptr};
    QLabel* lbl_chunk_bounds_{nullptr};
    QPushButton* btn_save_{nullptr};
    QPlainTextEdit* log_view_{nullptr};
};

}  // namespace chronovault::desktop
