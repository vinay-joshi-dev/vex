#pragma once

#include "chronovault/db/Repositories.hpp"

#include <QAbstractItemModel>
#include <QAbstractTableModel>

#include <memory>
#include <optional>
#include <vector>

namespace chronovault::desktop {

class SnapshotTreeModel : public QAbstractItemModel {
    Q_OBJECT

public:
    enum Column {
        ColName = 0,
        ColType,
        ColSize,
        ColModified,
        ColMerkle,
        ColCount
    };

    explicit SnapshotTreeModel(QObject* parent = nullptr);
    ~SnapshotTreeModel() override;

    void setEntries(const std::vector<db::SnapshotEntryRecord>& entries);
    void clear();

    [[nodiscard]] std::optional<db::SnapshotEntryRecord> entryAt(const QModelIndex& index) const;

    [[nodiscard]] QModelIndex index(int row, int column, const QModelIndex& parent) const override;
    [[nodiscard]] QModelIndex parent(const QModelIndex& child) const override;
    [[nodiscard]] int rowCount(const QModelIndex& parent) const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

private:
    struct Node {
        QString name;
        QString full_rel_path;
        std::optional<db::SnapshotEntryRecord> record;
        Node* parent{nullptr};
        std::vector<std::unique_ptr<Node>> children;
        int row_in_parent{0};
    };

    std::unique_ptr<Node> root_;
};

class FileVersionsModel : public QAbstractTableModel {
    Q_OBJECT

public:
    explicit FileVersionsModel(QObject* parent = nullptr);

    void setVersions(std::vector<db::FileVersionRecord> versions);
    [[nodiscard]] std::optional<db::FileVersionRecord> versionAt(int row) const;

    [[nodiscard]] int rowCount(const QModelIndex& parent) const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

private:
    std::vector<db::FileVersionRecord> versions_;
};

class ChunkTableModel : public QAbstractTableModel {
    Q_OBJECT

public:
    explicit ChunkTableModel(QObject* parent = nullptr);

    void setChunks(std::vector<db::ChunkRecord> chunks);

    [[nodiscard]] int rowCount(const QModelIndex& parent) const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

private:
    std::vector<db::ChunkRecord> chunks_;
};

}  // namespace chronovault::desktop
