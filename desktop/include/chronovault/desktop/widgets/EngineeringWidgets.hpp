#pragma once

#include "chronovault/db/Repositories.hpp"

#include <QFrame>
#include <QLabel>
#include <QWidget>

#include <array>
#include <cstdint>
#include <vector>

namespace chronovault::desktop {

class MetricTile : public QFrame {
    Q_OBJECT

public:
    explicit MetricTile(const QString& label, const QString& initial = QStringLiteral("-"), QWidget* parent = nullptr);
    void setValue(const QString& value, const QString& subtext = {});

private:
    QLabel* value_label_{nullptr};
    QLabel* sub_label_{nullptr};
};

class StorageBarWidget : public QWidget {
    Q_OBJECT

public:
    explicit StorageBarWidget(QWidget* parent = nullptr);
    void setMetrics(std::uint64_t logical_bytes, std::uint64_t chunk_raw_bytes, std::uint64_t physical_bytes);

    [[nodiscard]] QSize minimumSizeHint() const override { return QSize(240, 56); }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::uint64_t logical_{0};
    std::uint64_t raw_{0};
    std::uint64_t physical_{0};
};

class ChunkHistogramWidget : public QWidget {
    Q_OBJECT

public:
    explicit ChunkHistogramWidget(QWidget* parent = nullptr);
    void setChunks(const std::vector<db::ChunkRecord>& chunks);

    [[nodiscard]] QSize minimumSizeHint() const override { return QSize(320, 170); }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::array<std::uint64_t, 7> buckets_{};
    std::uint64_t total_chunks_{0};
};

class TimelineWidget : public QWidget {
    Q_OBJECT

public:
    explicit TimelineWidget(QWidget* parent = nullptr);

    void setSnapshots(std::vector<db::SnapshotRecord> snapshots);
    void setSelectedSnapshot(qint64 snapshotId);

    [[nodiscard]] QSize minimumSizeHint() const override { return QSize(400, 170); }

signals:
    void snapshotSelected(qint64 snapshotId);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;

private:
    struct NodeRect {
        qint64 id{0};
        QRect rect;
    };

    std::vector<db::SnapshotRecord> snapshots_;  // chronological oldest -> newest
    std::vector<NodeRect> hit_boxes_;
    qint64 selected_id_{-1};
};

}  // namespace chronovault::desktop
