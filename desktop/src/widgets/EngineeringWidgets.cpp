#include "chronovault/desktop/widgets/EngineeringWidgets.hpp"

#include "chronovault/desktop/FormatUtils.hpp"

#include <QMouseEvent>
#include <QPainter>
#include <QVBoxLayout>

#include <algorithm>

namespace chronovault::desktop {

MetricTile::MetricTile(const QString& label, const QString& initial, QWidget* parent)
    : QFrame(parent) {
    setProperty("surface", "metric");
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(12, 10, 12, 10);
    lay->setSpacing(3);

    auto* title = new QLabel(label, this);
    title->setProperty("role", "metricLabel");

    value_label_ = new QLabel(initial, this);
    value_label_->setProperty("role", "metricValue");

    sub_label_ = new QLabel(this);
    sub_label_->setProperty("role", "muted");
    sub_label_->setVisible(false);

    lay->addWidget(title);
    lay->addWidget(value_label_);
    lay->addWidget(sub_label_);
}

void MetricTile::setValue(const QString& value, const QString& subtext) {
    value_label_->setText(value);
    if (subtext.isEmpty()) {
        sub_label_->setVisible(false);
    } else {
        sub_label_->setText(subtext);
        sub_label_->setVisible(true);
    }
}

StorageBarWidget::StorageBarWidget(QWidget* parent) : QWidget(parent) {}

void StorageBarWidget::setMetrics(
    std::uint64_t logical_bytes,
    std::uint64_t chunk_raw_bytes,
    std::uint64_t physical_bytes) {
    logical_ = logical_bytes;
    raw_ = chunk_raw_bytes;
    physical_ = physical_bytes;
    update();
}

void StorageBarWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRect bar(0, 6, width(), 18);
    p.fillRect(bar, QColor("#111316"));
    p.setPen(QColor("#262B33"));
    p.drawRect(bar.adjusted(0, 0, -1, -1));

    const std::uint64_t denom = std::max<std::uint64_t>({logical_, physical_, 1ULL});
    const double phys_frac = std::clamp(static_cast<double>(physical_) / static_cast<double>(denom), 0.0, 1.0);
    const double raw_frac = std::clamp(static_cast<double>(raw_) / static_cast<double>(denom), 0.0, 1.0);

    const int phys_w = static_cast<int>(phys_frac * bar.width());
    const int raw_w = static_cast<int>(raw_frac * bar.width());

    // Dedup saved background (logical - raw)
    p.fillRect(bar.adjusted(1, 1, -1, -1), QColor("#1E293B"));
    // Compression savings region (raw_w)
    if (raw_w > 2) {
        p.fillRect(QRect(bar.x() + 1, bar.y() + 1, raw_w - 2, bar.height() - 2), QColor("#1D4ED8"));
    }
    // Physical disk region (phys_w)
    if (phys_w > 2) {
        p.fillRect(QRect(bar.x() + 1, bar.y() + 1, phys_w - 2, bar.height() - 2), QColor("#38BDF8"));
    }

    p.setPen(QColor("#94A3B8"));
    QFont f = font();
    f.setPointSize(9);
    p.setFont(f);

    const int y_leg = 34;
    p.fillRect(0, y_leg + 2, 10, 10, QColor("#38BDF8"));
    p.drawText(14, y_leg + 11, QString("Physical Stored (%1)").arg(format_bytes_qt(physical_)));

    p.fillRect(210, y_leg + 2, 10, 10, QColor("#1D4ED8"));
    p.drawText(224, y_leg + 11, QString("Unique Pre-Compression (%1)").arg(format_bytes_qt(raw_)));

    p.fillRect(460, y_leg + 2, 10, 10, QColor("#1E293B"));
    const std::uint64_t dedup_saved = logical_ > raw_ ? (logical_ - raw_) : 0ULL;
    p.drawText(474, y_leg + 11, QString("Dedup Eliminated (%1)").arg(format_bytes_qt(dedup_saved)));
}

ChunkHistogramWidget::ChunkHistogramWidget(QWidget* parent) : QWidget(parent) {}

void ChunkHistogramWidget::setChunks(const std::vector<db::ChunkRecord>& chunks) {
    buckets_.fill(0);
    total_chunks_ = chunks.size();
    for (const auto& c : chunks) {
        const auto sz = c.raw_size;
        if (sz < 8192ULL) ++buckets_[0];
        else if (sz < 16384ULL) ++buckets_[1];
        else if (sz < 32768ULL) ++buckets_[2];
        else if (sz < 65536ULL) ++buckets_[3];
        else if (sz < 131072ULL) ++buckets_[4];
        else if (sz < 262144ULL) ++buckets_[5];
        else ++buckets_[6];
    }
    update();
}

void ChunkHistogramWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    p.fillRect(rect(), QColor("#13161A"));
    p.setPen(QColor("#262B33"));
    p.drawRect(rect().adjusted(0, 0, -1, -1));

    if (total_chunks_ == 0) {
        p.setPen(QColor("#64748B"));
        p.drawText(rect(), Qt::AlignCenter, QStringLiteral("No chunks stored in vault yet."));
        return;
    }

    static constexpr const char* kLabels[7] = {
        "<8K", "8-16K", "16-32K", "32-64K", "64-128K", "128-256K", ">256K"
    };

    const std::uint64_t max_b = std::max<std::uint64_t>(
        1ULL, *std::max_element(buckets_.begin(), buckets_.end()));

    const int left = 24;
    const int right = 24;
    const int top = 20;
    const int bottom = 32;
    const int plot_w = std::max(10, width() - left - right);
    const int plot_h = std::max(10, height() - top - bottom);
    const int col_w = plot_w / 7;

    QFont f = font();
    f.setPointSize(9);
    p.setFont(f);

    for (int i = 0; i < 7; ++i) {
        const double frac = static_cast<double>(buckets_[static_cast<std::size_t>(i)]) /
                            static_cast<double>(max_b);
        const int bar_h = static_cast<int>(frac * (plot_h - 14));
        const int bx = left + i * col_w + 8;
        const int bw = std::max(12, col_w - 16);
        const int by = top + plot_h - bar_h;

        p.fillRect(bx, by, bw, bar_h, QColor("#3B82F6"));
        p.setPen(QColor("#CBD5E1"));
        p.drawText(QRect(bx - 6, by - 16, bw + 12, 14), Qt::AlignCenter,
                   QString::number(buckets_[static_cast<std::size_t>(i)]));
        p.setPen(QColor("#94A3B8"));
        p.drawText(QRect(bx - 8, top + plot_h + 6, bw + 16, 18), Qt::AlignCenter, kLabels[i]);
    }
}

TimelineWidget::TimelineWidget(QWidget* parent) : QWidget(parent) {
    setCursor(Qt::PointingHandCursor);
}

void TimelineWidget::setSnapshots(std::vector<db::SnapshotRecord> snapshots) {
    std::sort(snapshots.begin(), snapshots.end(),
              [](const db::SnapshotRecord& a, const db::SnapshotRecord& b) {
                  return a.id < b.id;
              });
    snapshots_ = std::move(snapshots);
    update();
}

void TimelineWidget::setSelectedSnapshot(qint64 snapshotId) {
    selected_id_ = snapshotId;
    update();
}

void TimelineWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    p.fillRect(rect(), QColor("#13161A"));
    p.setPen(QColor("#262B33"));
    p.drawRect(rect().adjusted(0, 0, -1, -1));

    hit_boxes_.clear();
    if (snapshots_.empty()) {
        p.setPen(QColor("#64748B"));
        p.drawText(rect(), Qt::AlignCenter, QStringLiteral("Create a snapshot to inspect the chronological timeline."));
        return;
    }

    const int margin_x = 76;
    const int axis_y = height() / 2 + 8;
    p.setPen(QPen(QColor("#2E3540"), 2));
    p.drawLine(margin_x, axis_y, width() - margin_x, axis_y);

    const int n = static_cast<int>(snapshots_.size());
    const int span_w = std::max(1, width() - margin_x * 2);

    QFont f = font();
    f.setPointSize(9);
    p.setFont(f);

    for (int i = 0; i < n; ++i) {
        const auto& snap = snapshots_[static_cast<std::size_t>(i)];
        const int cx = (n == 1)
                           ? (width() / 2)
                           : (margin_x + (i * span_w) / (n - 1));
        const bool selected = (snap.id == selected_id_);

        const QRect hit(cx - 42, axis_y - 44, 84, 88);
        hit_boxes_.push_back(NodeRect{snap.id, hit});

        // Node circle
        p.setPen(QPen(selected ? QColor("#60A5FA") : QColor("#475569"), selected ? 3 : 2));
        p.setBrush(selected ? QColor("#2563EB") : QColor("#1E242C"));
        p.drawEllipse(QPoint(cx, axis_y), 9, 9);

        // Label above
        p.setPen(selected ? QColor("#F8FAFC") : QColor("#CBD5E1"));
        const QString title = QString("#%1 %2").arg(snap.id).arg(QString::fromStdString(snap.name));
        p.drawText(QRect(cx - 55, axis_y - 44, 110, 18), Qt::AlignCenter,
                   fontMetrics().elidedText(title, Qt::ElideRight, 108));

        // Metrics below
        p.setPen(QColor("#94A3B8"));
        p.drawText(QRect(cx - 55, axis_y + 14, 110, 16), Qt::AlignCenter,
                   format_bytes_qt(snap.logical_bytes));
        p.setPen(QColor("#64748B"));
        p.drawText(QRect(cx - 55, axis_y + 30, 110, 16), Qt::AlignCenter,
                   QString("+%1").arg(format_bytes_qt(snap.unique_bytes)));
    }
}

void TimelineWidget::mousePressEvent(QMouseEvent* event) {
    for (const auto& hb : hit_boxes_) {
        if (hb.rect.contains(event->pos())) {
            selected_id_ = hb.id;
            update();
            emit snapshotSelected(hb.id);
            return;
        }
    }
    QWidget::mousePressEvent(event);
}

}  // namespace chronovault::desktop
