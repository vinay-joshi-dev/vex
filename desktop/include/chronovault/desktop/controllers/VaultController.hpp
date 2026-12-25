#pragma once

#include "chronovault/VaultService.hpp"

#include <QObject>
#include <QString>
#include <QStringList>

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>

namespace chronovault::desktop {

class VaultController : public QObject {
    Q_OBJECT

public:
    explicit VaultController(QObject* parent = nullptr);
    ~VaultController() override;

    [[nodiscard]] bool hasOpenVault() const;
    [[nodiscard]] bool isBusy() const;

public slots:
    void initVault(
        const QString& vaultDir,
        const VaultSettings& settings,
        const QString& passphrase);
    void openVault(const QString& vaultDir, const QString& passphrase = {});
    void unlockVault(const QString& passphrase);
    void closeVault();

    void refreshStatus();
    void addSource(const QString& dirPath, const QStringList& exclusions, bool ignoreHidden);
    void updateSourceExclusions(qint64 sourceId, const QStringList& exclusions, bool ignoreHidden);
    void removeSource(qint64 sourceId);
    void scanSource(qint64 sourceId);
    void createSnapshot(qint64 sourceId, const QString& name, bool verifyUnchanged);
    void inspectSnapshot(qint64 snapshotId);
    void compareSnapshots(qint64 snapA, qint64 snapB);
    void loadFileHistory(const QString& relativePath);
    void loadChunks();
    void deleteSnapshot(qint64 snapshotId);
    void runGc();
    void verifySnapshot(qint64 snapshotId, bool verifyPayloads);
    void verifyVault(bool verifyPayloads);
    void inspectRestoreConflicts(const RestoreOptions& options);
    void runRestore(const RestoreOptions& options);
    void runRecovery(bool removeOrphans);
    void updateSettings(const VaultSettings& settings);
    void cancelCurrentOperation();

signals:
    void busyChanged(bool busy, const QString& description);
    void progressUpdated(const QString& stage, const QString& detail, int percent);
    void statusUpdated(const chronovault::VaultStatusInfo& status);
    void scanCompleted(qint64 sourceId, const chronovault::ScanResult& result);
    void snapshotCreated(const chronovault::SnapshotSummary& summary);
    void snapshotInspected(const chronovault::SnapshotInspection& inspection);
    void diffComputed(const chronovault::SnapshotDiff& diff);
    void historyLoaded(const QString& relativePath, const std::vector<chronovault::db::FileVersionRecord>& versions);
    void chunksLoaded(const std::vector<chronovault::db::ChunkRecord>& chunks);
    void verificationCompleted(const chronovault::VaultVerificationReport& report);
    void singleVerificationCompleted(const chronovault::VerificationReport& report);
    void restoreConflictsChecked(
        const chronovault::RestoreOptions& options,
        const std::vector<chronovault::RestoreConflict>& conflicts);
    void restoreCompleted(const chronovault::RestoreReport& report);
    void gcCompleted(const chronovault::GcReport& report);
    void recoveryCompleted(const chronovault::RecoveryReport& report);
    void settingsUpdated(const chronovault::VaultSettings& settings);
    void vaultClosed();
    void logEntryReceived(const chronovault::LogEntry& entry);
    void operationFailed(const QString& title, const QString& detail);

private:
    void enqueueTask(const QString& description, std::function<void(std::stop_token)> task);
    void workerLoop();
    void attachLogger();
    void emitStatusLocked();

    mutable std::mutex service_mutex_;
    std::unique_ptr<VaultService> vault_;
    std::shared_ptr<Logger> logger_;

    mutable std::mutex queue_mutex_;
    std::condition_variable queue_cv_;
    std::deque<std::pair<QString, std::function<void(std::stop_token)>>> queue_;
    bool shutting_down_{false};
    bool busy_{false};
    std::stop_source current_stop_;
    std::jthread worker_;
};

}  // namespace chronovault::desktop

Q_DECLARE_METATYPE(chronovault::VaultStatusInfo)
Q_DECLARE_METATYPE(chronovault::ScanResult)
Q_DECLARE_METATYPE(chronovault::SnapshotSummary)
Q_DECLARE_METATYPE(chronovault::SnapshotInspection)
Q_DECLARE_METATYPE(chronovault::SnapshotDiff)
Q_DECLARE_METATYPE(std::vector<chronovault::db::FileVersionRecord>)
Q_DECLARE_METATYPE(std::vector<chronovault::db::ChunkRecord>)
Q_DECLARE_METATYPE(chronovault::VaultVerificationReport)
Q_DECLARE_METATYPE(chronovault::VerificationReport)
Q_DECLARE_METATYPE(chronovault::RestoreOptions)
Q_DECLARE_METATYPE(std::vector<chronovault::RestoreConflict>)
Q_DECLARE_METATYPE(chronovault::RestoreReport)
Q_DECLARE_METATYPE(chronovault::GcReport)
Q_DECLARE_METATYPE(chronovault::RecoveryReport)
Q_DECLARE_METATYPE(chronovault::VaultSettings)
Q_DECLARE_METATYPE(chronovault::LogEntry)
