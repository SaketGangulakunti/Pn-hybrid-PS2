// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef PNUI_FALLBACKVIZ_H
#define PNUI_FALLBACKVIZ_H

#include <QWidget>
#include <vector>

namespace pnui {

// Fallback-trigger visualizer: maps every discovered block onto a horizontal
// address axis. Green = native, red = fallback (hover shows the reason).
class FallbackViz : public QWidget {
  Q_OBJECT
 public:
  explicit FallbackViz(QWidget* parent = nullptr);

  void clear();
  void add_block(quint64 pc, bool native, const QString& reason);
  void set_range(quint64 lo, quint64 hi);

 protected:
  void paintEvent(QPaintEvent*) override;
  QSize sizeHint() const override { return QSize(1200, 220); }

 private:
  struct Entry {
    quint64 pc;
    bool native;
    QString reason;
  };
  std::vector<Entry> entries_;
  quint64 lo_ = 0, hi_ = ~0ull;
};

}  // namespace pnui

#endif  // PNUI_FALLBACKVIZ_H
