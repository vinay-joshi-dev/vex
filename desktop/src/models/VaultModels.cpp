#include "chronovault/desktop/models/VaultModels.hpp"

#include "chronovault/common/Types.hpp"
#include "chronovault/desktop/FormatUtils.hpp"

#include <QFont>

#include <algorithm>
#include <unordered_map>

namespace chronovault::desktop {

SnapshotTreeModel::SnapshotTreeModel(QObject* parent)
    : QAbstractItemModel(parent),
      root_(std::make_unique<Node>()) {}

SnapshotTreeModel::~SnapshotTreeModel() = default;

void SnapshotTreeModel::clear() {
    beginResetModel();
    root_ = std::make_unique<Node>();
    endResetModel();
}

void SnapshotTreeModel::setEntries(const std::vector<db::SnapshotEntryRecord>& entries) {
    beginResetModel();
    root_ = std::make_unique<Node>();
    std::unordered_map<std::string, Node*> dir_map;
    dir_map.emplace("", root_.get());

    auto ensure_dir = [&](const std::string& rel_dir) -> Node* {
        if (const auto it = dir_map.find(rel_dir); it != dir_map.end()) {
            return it->second;
        }
        Node* cur = root_.get();
        std::size_t start = 0;
        std::string accum;
        while (start < rel_dir.size()) {
            const auto slash = rel_dir.find('/', start);
            const std::string seg = slash == std::string::npos
                                        ? rel_dir.substr(start)
                                        : rel_dir.substr(start, slash - start);
            if (!seg.empty()) {
                accum = accum.empty() ? seg : (accum + "/" + seg);
                if (const auto it = dir_map.find(accum); it != dir_map.end()) {
                    cur = it->second;
                } else {
                    auto child = std::make_unique<Node>();
                    child->name = QString::fromStdString(seg);
                    child->full_rel_path = QString::fromStdString(accum);
                    child->parent = cur;
                    child->row_in_parent = static_cast<int>(cur->children.size());
                    Node* raw = child.get();
                    cur->children.push_back(std::move(child));
                    dir_map.emplace(accum, raw);
                    cur = raw;
                }
            }
            if (slash == std::string::npos) break;
            start = slash + 1;
        }
        return cur;
    };

    for (const auto& e : entries) {
        if (e.entry_type == 2U) {
            Node* d = ensure_dir(e.relative_path);
            d->record = e;
        } else {
            const auto slash = e.relative_path.rfind('/');
            Node* parent_node = slash == std::string::npos
                                    ? root_.get()
                                    : ensure_dir(e.relative_path.substr(0, slash));
            const std::string base = slash == std::string::npos
                                         ? e.relative_path
                                         : e.relative_path.substr(slash + 1);
            auto child = std::make_unique<Node>();
            child->name = QString::fromStdString(base);
            child->full_rel_path = QString::fromStdString(e.relative_path);
            child->record = e;
            child->parent = parent_node;
            child->row_in_parent = static_cast<int>(parent_node->children.size());
            parent_node->children.push_back(std::move(child));
        }
    }

    // Sort directories before files at every level
    auto sort_recursive = [](auto& self, Node* n) -> void {
        std::sort(n->children.begin(), n->children.end(),
                  [](const std::unique_ptr<Node>& a, const std::unique_ptr<Node>& b) {
                      const bool a_dir = !a->children.empty() || (a->record && a->record->entry_type == 2U);
                      const bool b_dir = !b->children.empty() || (b->record && b->record->entry_type == 2U);
                      if (a_dir != b_dir) return a_dir > b_dir;
                      return a->name.compare(b->name, Qt::CaseInsensitive) < 0;
                  });
        for (std::size_t i = 0; i < n->children.size(); ++i) {
            n->children[i]->row_in_parent = static_cast<int>(i);
            self(self, n->children[i].get());
        }
    };
    sort_recursive(sort_recursive, root_.get());
    endResetModel();
}

std::optional<db::SnapshotEntryRecord> SnapshotTreeModel::entryAt(const QModelIndex& index) const {
    if (!index.isValid()) return std::nullopt;
    const auto* node = static_cast<const Node*>(index.internalPointer());
    if (node == nullptr) return std::nullopt;
    if (node->record.has_value()) return node->record;
    db::SnapshotEntryRecord synth;
    synth.relative_path = node->full_rel_path.toStdString();
    synth.entry_type = 2U;
    return synth;
}

QModelIndex SnapshotTreeModel::index(int row, int column, const QModelIndex& parent) const {
    if (!hasIndex(row, column, parent)) return {};
    const Node* parent_node = parent.isValid()
                                  ? static_cast<const Node*>(parent.internalPointer())
                                  : root_.get();
    if (row < 0 || static_cast<std::size_t>(row) >= parent_node->children.size()) {
        return {};
    }
    return createIndex(row, column, parent_node->children[static_cast<std::size_t>(row)].get());
}

QModelIndex SnapshotTreeModel::parent(const QModelIndex& child) const {
    if (!child.isValid()) return {};
    const auto* node = static_cast<const Node*>(child.internalPointer());
    if (node == nullptr || node->parent == nullptr || node->parent == root_.get()) {
        return {};
    }
    return createIndex(node->parent->row_in_parent, 0, node->parent);
}

int SnapshotTreeModel::rowCount(const QModelIndex& parent) const {
    if (parent.column() > 0) return 0;
    const Node* parent_node = parent.isValid()
                                  ? static_cast<const Node*>(parent.internalPointer())
                                  : root_.get();
    return static_cast<int>(parent_node->children.size());
}

int SnapshotTreeModel::columnCount(const QModelIndex&) const {
    return ColCount;
}

QVariant SnapshotTreeModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid()) return {};
    const auto* node = static_cast<const Node*>(index.internalPointer());
    if (node == nullptr) return {};

    if (role == Qt::FontRole && index.column() == ColMerkle) {
        QFont f(QStringLiteral("Consolas"));
        f.setStyleHint(QFont::Monospace);
        return f;
    }

    if (role == Qt::TextAlignmentRole && index.column() == ColSize) {
        return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
    }

    if (role != Qt::DisplayRole) return {};

    const bool is_dir = !node->children.empty() || (node->record && node->record->entry_type == 2U);
    switch (index.column()) {
        case ColName:
            return node->name;
        case ColType:
            if (is_dir) return QStringLiteral("Directory");
            if (node->record && node->record->entry_type == 3U) return QStringLiteral("Symlink");
            return QStringLiteral("File");
        case ColSize:
            if (is_dir || !node->record) return QStringLiteral("-");
            return format_bytes_qt(node->record->size_bytes);
        case ColModified:
            if (!node->record) return QStringLiteral("-");
            return format_timestamp_ns(node->record->mtime_ns);
        case ColMerkle:
            if (!node->record || !node->record->file_merkle.has_value()) return QStringLiteral("-");
            return short_hex(QString::fromStdString(digest_to_hex(*node->record->file_merkle)), 16);
        default:
            return {};
    }
}

QVariant SnapshotTreeModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
    switch (section) {
        case ColName: return QStringLiteral("Name");
        case ColType: return QStringLiteral("Type");
        case ColSize: return QStringLiteral("Size");
        case ColModified: return QStringLiteral("Modified");
        case ColMerkle: return QStringLiteral("File Merkle (BLAKE3)");
        default: return {};
    }
}

FileVersionsModel::FileVersionsModel(QObject* parent) : QAbstractTableModel(parent) {}

void FileVersionsModel::setVersions(std::vector<db::FileVersionRecord> versions) {
    beginResetModel();
    versions_ = std::move(versions);
    endResetModel();
}

std::optional<db::FileVersionRecord> FileVersionsModel::versionAt(int row) const {
    if (row < 0 || static_cast<std::size_t>(row) >= versions_.size()) return std::nullopt;
    return versions_[static_cast<std::size_t>(row)];
}

int FileVersionsModel::rowCount(const QModelIndex&) const {
    return static_cast<int>(versions_.size());
}

int FileVersionsModel::columnCount(const QModelIndex&) const {
    return 4;
}

QVariant FileVersionsModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || static_cast<std::size_t>(index.row()) >= versions_.size()) return {};
    const auto& v = versions_[static_cast<std::size_t>(index.row())];
    if (role == Qt::FontRole && index.column() == 3) {
        QFont f(QStringLiteral("Consolas"));
        f.setStyleHint(QFont::Monospace);
        return f;
    }
    if (role != Qt::DisplayRole) return {};
    switch (index.column()) {
        case 0: return QString("#%1  %2").arg(v.snapshot_id).arg(QString::fromStdString(v.snapshot_name));
        case 1: return format_bytes_qt(v.size_bytes);
        case 2: return format_timestamp_ns(v.snapshot_created_at);
        case 3: return v.file_merkle ? short_hex(QString::fromStdString(digest_to_hex(*v.file_merkle)), 16) : QStringLiteral("-");
        default: return {};
    }
}

QVariant FileVersionsModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
    switch (section) {
        case 0: return QStringLiteral("Snapshot");
        case 1: return QStringLiteral("Size");
        case 2: return QStringLiteral("Snapshot Time");
        case 3: return QStringLiteral("Merkle Digest");
        default: return {};
    }
}

ChunkTableModel::ChunkTableModel(QObject* parent) : QAbstractTableModel(parent) {}

void ChunkTableModel::setChunks(std::vector<db::ChunkRecord> chunks) {
    beginResetModel();
    chunks_ = std::move(chunks);
    endResetModel();
}

int ChunkTableModel::rowCount(const QModelIndex&) const {
    return static_cast<int>(chunks_.size());
}

int ChunkTableModel::columnCount(const QModelIndex&) const {
    return 5;
}

QVariant ChunkTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || static_cast<std::size_t>(index.row()) >= chunks_.size()) return {};
    const auto& c = chunks_[static_cast<std::size_t>(index.row())];
    if (role == Qt::FontRole && index.column() == 0) {
        QFont f(QStringLiteral("Consolas"));
        f.setStyleHint(QFont::Monospace);
        return f;
    }
    if (role != Qt::DisplayRole) return {};
    switch (index.column()) {
        case 0: return QString::fromStdString(digest_to_hex(c.hash));
        case 1: return format_bytes_qt(c.raw_size);
        case 2: return format_bytes_qt(c.stored_size);
        case 3: {
            QStringList flags;
            if ((c.flags & 1U) != 0U) flags << QStringLiteral("ZSTD");
            if ((c.flags & 2U) != 0U) flags << QStringLiteral("AEAD");
            return flags.isEmpty() ? QStringLiteral("RAW") : flags.join(QStringLiteral(" + "));
        }
        case 4: return static_cast<qlonglong>(c.ref_count);
        default: return {};
    }
}

QVariant ChunkTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
    switch (section) {
        case 0: return QStringLiteral("BLAKE3 Chunk Digest");
        case 1: return QStringLiteral("Raw Size");
        case 2: return QStringLiteral("Stored Size");
        case 3: return QStringLiteral("Encoding");
        case 4: return QStringLiteral("Ref Count");
        default: return {};
    }
}

}  // namespace chronovault::desktop
