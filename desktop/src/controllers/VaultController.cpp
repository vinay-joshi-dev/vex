#include "chronovault/desktop/controllers/VaultController.hpp"

#include "chronovault/platform/Platform.hpp"

#include <QMetaObject>

namespace chronovault::desktop {
namespace {

std::filesystem::path to_path(const QString& qs) {
    const QByteArray utf8 = qs.toUtf8();
    return platform::utf8_to_path(std::string_view(utf8.constData(), static_cast<std::size_t>(utf8.size())));
}

QString to_qstring(const std::string& s) {
    return QString::fromUtf8(s.data(), static_cast<int>(s.size()));
}

}  // namespace

VaultController::VaultController(QObject* parent)
    : QObject(parent),
      logger_(std::make_shared<Logger>(LogLevel::Info, false)) {
    qRegisterMetaType<chronovault::VaultStatusInfo>();
    qRegisterMetaType<chronovault::ScanResult>();
    qRegisterMetaType<chronovault::SnapshotSummary>();
    qRegisterMetaType<chronovault::SnapshotInspection>();
    qRegisterMetaType<chronovault::SnapshotDiff>();
    qRegisterMetaType<std::vector<chronovault::db::FileVersionRecord>>();
    qRegisterMetaType<std::vector<chronovault::db::ChunkRecord>>();
    qRegisterMetaType<chronovault::VaultVerificationReport>();
    qRegisterMetaType<chronovault::VerificationReport>();
    qRegisterMetaType<chronovault::RestoreOptions>();
    qRegisterMetaType<std::vector<chronovault::RestoreConflict>>();
    qRegisterMetaType<chronovault::RestoreReport>();
    qRegisterMetaType<chronovault::GcReport>();
    qRegisterMetaType<chronovault::RecoveryReport>();
    qRegisterMetaType<chronovault::VaultSettings>();
    qRegisterMetaType<chronovault::LogEntry>();

    attachLogger();
    worker_ = std::jthread([this]() { workerLoop(); });
}

VaultController::~VaultController() {
    {
        std::lock_guard lock(queue_mutex_);
        shutting_down_ = true;
        current_stop_.request_stop();
    }
    queue_cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

void VaultController::attachLogger() {
    logger_->set_callback([this](const LogEntry& entry) {
        QMetaObject::invokeMethod(
            this,
            [this, entry]() { emit logEntryReceived(entry); },
            Qt::QueuedConnection);
    });
}

bool VaultController::hasOpenVault() const {
    std::lock_guard lock(service_mutex_);
    return vault_ != nullptr;
}

bool VaultController::isBusy() const {
    std::lock_guard lock(queue_mutex_);
    return busy_;
}

void VaultController::enqueueTask(
    const QString& description,
    std::function<void(std::stop_token)> task) {
    {
        std::lock_guard lock(queue_mutex_);
        if (shutting_down_) return;
        queue_.emplace_back(description, std::move(task));
    }
    queue_cv_.notify_one();
}

void VaultController::cancelCurrentOperation() {
    std::lock_guard lock(queue_mutex_);
    current_stop_.request_stop();
}

void VaultController::workerLoop() {
    while (true) {
        std::pair<QString, std::function<void(std::stop_token)>> item;
        std::stop_token token;
        {
            std::unique_lock lock(queue_mutex_);
            queue_cv_.wait(lock, [this]() { return shutting_down_ || !queue_.empty(); });
            if (shutting_down_ && queue_.empty()) {
                return;
            }
            item = std::move(queue_.front());
            queue_.pop_front();
            busy_ = true;
            current_stop_ = std::stop_source{};
            token = current_stop_.get_token();
        }

        const QString desc = item.first;
        QMetaObject::invokeMethod(
            this,
            [this, desc]() { emit busyChanged(true, desc); },
            Qt::QueuedConnection);

        item.second(token);

        {
            std::lock_guard lock(queue_mutex_);
            busy_ = false;
        }
        QMetaObject::invokeMethod(
            this,
            [this]() { emit busyChanged(false, QString{}); },
            Qt::QueuedConnection);
    }
}

void VaultController::emitStatusLocked() {
    if (!vault_) return;
    auto st = vault_->status();
    if (!st.has_value()) {
        const QString msg = to_qstring(st.error().format());
        QMetaObject::invokeMethod(
            this,
            [this, msg]() { emit operationFailed(QStringLiteral("Status Error"), msg); },
            Qt::QueuedConnection);
        return;
    }
    auto val = std::move(*st);
    QMetaObject::invokeMethod(
        this,
        [this, val = std::move(val)]() { emit statusUpdated(val); },
        Qt::QueuedConnection);
}

void VaultController::initVault(
    const QString& vaultDir,
    const VaultSettings& settings,
    const QString& passphrase) {
    enqueueTask(QStringLiteral("Initializing vault..."), [=, this](std::stop_token) {
        const std::string pw_utf8 = passphrase.toStdString();
        const std::optional<std::string_view> pw =
            settings.encrypted ? std::optional<std::string_view>(pw_utf8) : std::nullopt;
        auto res = VaultService::init_vault(to_path(vaultDir), settings, pw, false, logger_);
        if (!res.has_value()) {
            const QString msg = to_qstring(res.error().format());
            QMetaObject::invokeMethod(
                this,
                [this, msg]() { emit operationFailed(QStringLiteral("Initialize Vault Failed"), msg); },
                Qt::QueuedConnection);
            return;
        }
        std::lock_guard lock(service_mutex_);
        vault_ = std::move(*res);
        emitStatusLocked();
    });
}

void VaultController::openVault(const QString& vaultDir, const QString& passphrase) {
    enqueueTask(QStringLiteral("Opening vault..."), [=, this](std::stop_token) {
        const std::string pw_utf8 = passphrase.toStdString();
        const std::optional<std::string_view> pw =
            pw_utf8.empty() ? std::nullopt : std::optional<std::string_view>(pw_utf8);
        auto res = VaultService::open_vault(to_path(vaultDir), pw, logger_);
        if (!res.has_value()) {
            const QString msg = to_qstring(res.error().format());
            QMetaObject::invokeMethod(
                this,
                [this, msg]() { emit operationFailed(QStringLiteral("Open Vault Failed"), msg); },
                Qt::QueuedConnection);
            return;
        }
        std::lock_guard lock(service_mutex_);
        vault_ = std::move(*res);
        emitStatusLocked();
    });
}

void VaultController::unlockVault(const QString& passphrase) {
    enqueueTask(QStringLiteral("Unlocking encrypted vault..."), [=, this](std::stop_token) {
        std::lock_guard lock(service_mutex_);
        if (!vault_) return;
        auto res = vault_->unlock(passphrase.toStdString());
        if (!res.has_value()) {
            const QString msg = to_qstring(res.error().format());
            QMetaObject::invokeMethod(
                this,
                [this, msg]() { emit operationFailed(QStringLiteral("Unlock Failed"), msg); },
                Qt::QueuedConnection);
            return;
        }
        emitStatusLocked();
    });
}

void VaultController::closeVault() {
    enqueueTask(QStringLiteral("Closing vault..."), [this](std::stop_token) {
        {
            std::lock_guard lock(service_mutex_);
            vault_.reset();
        }
        QMetaObject::invokeMethod(
            this,
            [this]() { emit vaultClosed(); },
            Qt::QueuedConnection);
    });
}

void VaultController::refreshStatus() {
    enqueueTask(QStringLiteral("Refreshing vault status..."), [this](std::stop_token) {
        std::lock_guard lock(service_mutex_);
        emitStatusLocked();
    });
}

void VaultController::addSource(
    const QString& dirPath,
    const QStringList& exclusions,
    bool ignoreHidden) {
    enqueueTask(QStringLiteral("Adding source directory..."), [=, this](std::stop_token) {
        std::lock_guard lock(service_mutex_);
        if (!vault_) return;
        std::vector<std::string> ex;
        ex.reserve(static_cast<std::size_t>(exclusions.size()));
        for (const auto& s : exclusions) ex.push_back(s.toStdString());
        auto res = vault_->add_source(to_path(dirPath), ex, ignoreHidden);
        if (!res.has_value()) {
            const QString msg = to_qstring(res.error().format());
            QMetaObject::invokeMethod(
                this,
                [this, msg]() { emit operationFailed(QStringLiteral("Add Source Failed"), msg); },
                Qt::QueuedConnection);
            return;
        }
        emitStatusLocked();
    });
}

void VaultController::updateSourceExclusions(
    qint64 sourceId,
    const QStringList& exclusions,
    bool ignoreHidden) {
    enqueueTask(QStringLiteral("Updating exclusions..."), [=, this](std::stop_token) {
        std::lock_guard lock(service_mutex_);
        if (!vault_) return;
        std::vector<std::string> ex;
        for (const auto& s : exclusions) ex.push_back(s.toStdString());
        auto res = vault_->update_source_exclusions(sourceId, ex, ignoreHidden);
        if (!res.has_value()) {
            const QString msg = to_qstring(res.error().format());
            QMetaObject::invokeMethod(
                this,
                [this, msg]() { emit operationFailed(QStringLiteral("Update Exclusions Failed"), msg); },
                Qt::QueuedConnection);
            return;
        }
        emitStatusLocked();
    });
}

void VaultController::removeSource(qint64 sourceId) {
    enqueueTask(QStringLiteral("Removing source..."), [=, this](std::stop_token) {
        std::lock_guard lock(service_mutex_);
        if (!vault_) return;
        auto res = vault_->remove_source(sourceId);
        if (!res.has_value()) {
            const QString msg = to_qstring(res.error().format());
            QMetaObject::invokeMethod(
                this,
                [this, msg]() { emit operationFailed(QStringLiteral("Remove Source Failed"), msg); },
                Qt::QueuedConnection);
            return;
        }
        emitStatusLocked();
    });
}

void VaultController::scanSource(qint64 sourceId) {
    enqueueTask(QStringLiteral("Scanning source directory..."), [=, this](std::stop_token token) {
        std::lock_guard lock(service_mutex_);
        if (!vault_) return;
        auto res = vault_->scan_source(sourceId, token, [this](const ScanStats& st, std::string_view cur) {
            const QString detail = QString("%1 files (%2)").arg(st.files_scanned).arg(QString::fromUtf8(cur.data(), static_cast<int>(cur.size())));
            QMetaObject::invokeMethod(
                this,
                [this, detail]() { emit progressUpdated(QStringLiteral("Scanning"), detail, -1); },
                Qt::QueuedConnection);
        });
        if (!res.has_value()) {
            const QString msg = to_qstring(res.error().format());
            QMetaObject::invokeMethod(
                this,
                [this, msg]() { emit operationFailed(QStringLiteral("Scan Failed"), msg); },
                Qt::QueuedConnection);
            return;
        }
        auto val = std::move(*res);
        QMetaObject::invokeMethod(
            this,
            [this, sourceId, val = std::move(val)]() { emit scanCompleted(sourceId, val); },
            Qt::QueuedConnection);
    });
}

void VaultController::createSnapshot(qint64 sourceId, const QString& name, bool verifyUnchanged) {
    enqueueTask(QStringLiteral("Creating snapshot..."), [=, this](std::stop_token token) {
        std::lock_guard lock(service_mutex_);
        if (!vault_) return;
        auto res = vault_->create_snapshot(
            sourceId,
            name.toStdString(),
            verifyUnchanged,
            std::nullopt,
            token,
            [this](const SnapshotProgress& p) {
                const int pct = p.files_total > 0
                                    ? static_cast<int>((p.files_done * 100ULL) / p.files_total)
                                    : -1;
                const QString stage = to_qstring(p.stage);
                const QString path = to_qstring(p.current_path);
                QMetaObject::invokeMethod(
                    this,
                    [this, stage, path, pct]() { emit progressUpdated(stage, path, pct); },
                    Qt::QueuedConnection);
            });
        if (!res.has_value()) {
            const QString msg = to_qstring(res.error().format());
            QMetaObject::invokeMethod(
                this,
                [this, msg]() { emit operationFailed(QStringLiteral("Snapshot Failed"), msg); },
                Qt::QueuedConnection);
            return;
        }
        auto val = std::move(*res);
        QMetaObject::invokeMethod(
            this,
            [this, val = std::move(val)]() { emit snapshotCreated(val); },
            Qt::QueuedConnection);
        emitStatusLocked();
    });
}

void VaultController::inspectSnapshot(qint64 snapshotId) {
    enqueueTask(QStringLiteral("Loading snapshot tree..."), [=, this](std::stop_token) {
        std::lock_guard lock(service_mutex_);
        if (!vault_) return;
        auto res = vault_->inspect_snapshot(snapshotId);
        if (!res.has_value()) {
            const QString msg = to_qstring(res.error().format());
            QMetaObject::invokeMethod(
                this,
                [this, msg]() { emit operationFailed(QStringLiteral("Inspect Snapshot Failed"), msg); },
                Qt::QueuedConnection);
            return;
        }
        auto val = std::move(*res);
        QMetaObject::invokeMethod(
            this,
            [this, val = std::move(val)]() { emit snapshotInspected(val); },
            Qt::QueuedConnection);
    });
}

void VaultController::compareSnapshots(qint64 snapA, qint64 snapB) {
    enqueueTask(QStringLiteral("Comparing snapshots..."), [=, this](std::stop_token) {
        std::lock_guard lock(service_mutex_);
        if (!vault_) return;
        auto res = vault_->compare_snapshots(snapA, snapB);
        if (!res.has_value()) {
            const QString msg = to_qstring(res.error().format());
            QMetaObject::invokeMethod(
                this,
                [this, msg]() { emit operationFailed(QStringLiteral("Compare Snapshots Failed"), msg); },
                Qt::QueuedConnection);
            return;
        }
        auto val = std::move(*res);
        QMetaObject::invokeMethod(
            this,
            [this, val = std::move(val)]() { emit diffComputed(val); },
            Qt::QueuedConnection);
    });
}

void VaultController::loadFileHistory(const QString& relativePath) {
    enqueueTask(QStringLiteral("Loading file history..."), [=, this](std::stop_token) {
        std::lock_guard lock(service_mutex_);
        if (!vault_) return;
        auto res = vault_->file_history(relativePath.toStdString());
        if (!res.has_value()) {
            const QString msg = to_qstring(res.error().format());
            QMetaObject::invokeMethod(
                this,
                [this, msg]() { emit operationFailed(QStringLiteral("File History Failed"), msg); },
                Qt::QueuedConnection);
            return;
        }
        auto val = std::move(*res);
        QMetaObject::invokeMethod(
            this,
            [this, relativePath, val = std::move(val)]() { emit historyLoaded(relativePath, val); },
            Qt::QueuedConnection);
    });
}

void VaultController::loadChunks() {
    enqueueTask(QStringLiteral("Inspecting physical chunk index..."), [this](std::stop_token) {
        std::lock_guard lock(service_mutex_);
        if (!vault_) return;
        auto res = vault_->list_chunks();
        if (!res.has_value()) {
            const QString msg = to_qstring(res.error().format());
            QMetaObject::invokeMethod(
                this,
                [this, msg]() { emit operationFailed(QStringLiteral("Chunk Inspection Failed"), msg); },
                Qt::QueuedConnection);
            return;
        }
        auto val = std::move(*res);
        QMetaObject::invokeMethod(
            this,
            [this, val = std::move(val)]() { emit chunksLoaded(val); },
            Qt::QueuedConnection);
    });
}

void VaultController::deleteSnapshot(qint64 snapshotId) {
    enqueueTask(QStringLiteral("Deleting snapshot..."), [=, this](std::stop_token) {
        std::lock_guard lock(service_mutex_);
        if (!vault_) return;
        auto res = vault_->delete_snapshot(snapshotId);
        if (!res.has_value()) {
            const QString msg = to_qstring(res.error().format());
            QMetaObject::invokeMethod(
                this,
                [this, msg]() { emit operationFailed(QStringLiteral("Delete Snapshot Failed"), msg); },
                Qt::QueuedConnection);
            return;
        }
        emitStatusLocked();
    });
}

void VaultController::runGc() {
    enqueueTask(QStringLiteral("Running garbage collection..."), [this](std::stop_token token) {
        std::lock_guard lock(service_mutex_);
        if (!vault_) return;
        auto res = vault_->run_gc(token);
        if (!res.has_value()) {
            const QString msg = to_qstring(res.error().format());
            QMetaObject::invokeMethod(
                this,
                [this, msg]() { emit operationFailed(QStringLiteral("Garbage Collection Failed"), msg); },
                Qt::QueuedConnection);
            return;
        }
        auto val = std::move(*res);
        QMetaObject::invokeMethod(
            this,
            [this, val = std::move(val)]() { emit gcCompleted(val); },
            Qt::QueuedConnection);
        emitStatusLocked();
    });
}

void VaultController::verifySnapshot(qint64 snapshotId, bool verifyPayloads) {
    enqueueTask(QStringLiteral("Verifying snapshot integrity..."), [=, this](std::stop_token token) {
        std::lock_guard lock(service_mutex_);
        if (!vault_) return;
        auto res = vault_->verify_snapshot(
            snapshotId,
            verifyPayloads,
            token,
            [this](std::uint64_t checked, std::string_view detail) {
                const QString msg = QString("Checked %1 file(s): %2")
                                        .arg(checked)
                                        .arg(QString::fromUtf8(detail.data(), static_cast<int>(detail.size())));
                QMetaObject::invokeMethod(
                    this,
                    [this, msg]() { emit progressUpdated(QStringLiteral("Verifying"), msg, -1); },
                    Qt::QueuedConnection);
            });
        if (!res.has_value()) {
            const QString msg = to_qstring(res.error().format());
            QMetaObject::invokeMethod(
                this,
                [this, msg]() { emit operationFailed(QStringLiteral("Verification Failed"), msg); },
                Qt::QueuedConnection);
            return;
        }
        auto val = std::move(*res);
        QMetaObject::invokeMethod(
            this,
            [this, val = std::move(val)]() { emit singleVerificationCompleted(val); },
            Qt::QueuedConnection);
    });
}

void VaultController::verifyVault(bool verifyPayloads) {
    enqueueTask(QStringLiteral("Verifying full vault integrity..."), [=, this](std::stop_token token) {
        std::lock_guard lock(service_mutex_);
        if (!vault_) return;
        auto res = vault_->verify_vault(
            verifyPayloads,
            token,
            [this](std::uint64_t checked, std::string_view detail) {
                const QString msg = QString("Checked %1 file(s): %2")
                                        .arg(checked)
                                        .arg(QString::fromUtf8(detail.data(), static_cast<int>(detail.size())));
                QMetaObject::invokeMethod(
                    this,
                    [this, msg]() { emit progressUpdated(QStringLiteral("Verifying"), msg, -1); },
                    Qt::QueuedConnection);
            });
        if (!res.has_value()) {
            const QString msg = to_qstring(res.error().format());
            QMetaObject::invokeMethod(
                this,
                [this, msg]() { emit operationFailed(QStringLiteral("Vault Verification Failed"), msg); },
                Qt::QueuedConnection);
            return;
        }
        auto val = std::move(*res);
        QMetaObject::invokeMethod(
            this,
            [this, val = std::move(val)]() { emit verificationCompleted(val); },
            Qt::QueuedConnection);
    });
}

void VaultController::inspectRestoreConflicts(const RestoreOptions& options) {
    enqueueTask(QStringLiteral("Inspecting restore conflicts..."), [=, this](std::stop_token) {
        std::lock_guard lock(service_mutex_);
        if (!vault_) return;
        auto res = vault_->inspect_restore_conflicts(options);
        if (!res.has_value()) {
            const QString msg = to_qstring(res.error().format());
            QMetaObject::invokeMethod(
                this,
                [this, msg]() { emit operationFailed(QStringLiteral("Conflict Check Failed"), msg); },
                Qt::QueuedConnection);
            return;
        }
        auto val = std::move(*res);
        QMetaObject::invokeMethod(
            this,
            [this, options, val = std::move(val)]() { emit restoreConflictsChecked(options, val); },
            Qt::QueuedConnection);
    });
}

void VaultController::runRestore(const RestoreOptions& options) {
    enqueueTask(QStringLiteral("Restoring snapshot data..."), [=, this](std::stop_token token) {
        std::lock_guard lock(service_mutex_);
        if (!vault_) return;
        auto res = vault_->restore(
            options,
            token,
            [this](std::uint64_t done, std::uint64_t total, std::string_view cur) {
                const int pct = total > 0 ? static_cast<int>((done * 100ULL) / total) : -1;
                const QString detail = QString::fromUtf8(cur.data(), static_cast<int>(cur.size()));
                QMetaObject::invokeMethod(
                    this,
                    [this, detail, pct]() { emit progressUpdated(QStringLiteral("Restoring"), detail, pct); },
                    Qt::QueuedConnection);
            });
        if (!res.has_value()) {
            const QString msg = to_qstring(res.error().format());
            QMetaObject::invokeMethod(
                this,
                [this, msg]() { emit operationFailed(QStringLiteral("Restore Failed"), msg); },
                Qt::QueuedConnection);
            return;
        }
        auto val = std::move(*res);
        QMetaObject::invokeMethod(
            this,
            [this, val = std::move(val)]() { emit restoreCompleted(val); },
            Qt::QueuedConnection);
        emitStatusLocked();
    });
}

void VaultController::runRecovery(bool removeOrphans) {
    enqueueTask(QStringLiteral("Running crash recovery..."), [=, this](std::stop_token) {
        std::lock_guard lock(service_mutex_);
        if (!vault_) return;
        auto res = vault_->run_recovery(removeOrphans);
        if (!res.has_value()) {
            const QString msg = to_qstring(res.error().format());
            QMetaObject::invokeMethod(
                this,
                [this, msg]() { emit operationFailed(QStringLiteral("Recovery Failed"), msg); },
                Qt::QueuedConnection);
            return;
        }
        auto val = std::move(*res);
        QMetaObject::invokeMethod(
            this,
            [this, val = std::move(val)]() { emit recoveryCompleted(val); },
            Qt::QueuedConnection);
        emitStatusLocked();
    });
}

void VaultController::updateSettings(const VaultSettings& settings) {
    enqueueTask(QStringLiteral("Updating vault settings..."), [=, this](std::stop_token) {
        std::lock_guard lock(service_mutex_);
        if (!vault_) return;
        auto res = vault_->update_settings(settings);
        if (!res.has_value()) {
            const QString msg = to_qstring(res.error().format());
            QMetaObject::invokeMethod(
                this,
                [this, msg]() { emit operationFailed(QStringLiteral("Settings Error"), msg); },
                Qt::QueuedConnection);
            return;
        }
        QMetaObject::invokeMethod(
            this,
            [this, settings]() { emit settingsUpdated(settings); },
            Qt::QueuedConnection);
        emitStatusLocked();
    });
}

}  // namespace chronovault::desktop
