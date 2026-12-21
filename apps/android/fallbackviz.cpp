// SPDX-License-Identifier: GPL-3.0-or-later
#include "fallbackviz.h"

#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>

using namespace pnui;

FallbackViz::FallbackViz(QWidget* parent) : QWidget(parent) {
  setMouseTracking(true);
}

void FallbackViz::clear() { entries_.clear(); }

void FallbackViz::add_block(quint64 pc, bool native, const QString& reason) {
  entries_.push_back({pc, native, reason});
}

void FallbackViz::set_range(quint64 lo, quint64 hi) {
  lo_ = lo;
  hi_ = hi > lo ? hi : lo + 1;
}

void FallbackViz::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.fillRect(rect(), Qt::white);

  const int m = 24;
  const double w = width() - 2 * m;
  const quint64 span = hi_ - lo_ + 1;
  if (span == 0 || entries_.empty()) {
    p.setPen(Qt::gray);
    p.drawText(rect(), Qt::AlignCenter, tr("no analysis loaded"));
    return;
  }

  // scale ticks
  p.setPen(QPen(Qt::lightGray, 1));
  QFont f = p.font();
  f.setPointSizeF(8.0);
  p.setFont(f);
  for (int i = 0; i <= 8; i++) {
    int x = m + int(w * i / 8.0);
    p.drawLine(x, 12, x, height() - 26);
    p.setPen(Qt::gray);
    p.drawText(QRect(x - 60, height() - 22, 120, 18), Qt::AlignHCenter,
               QString("0x%1").arg(lo_ + span * i / 8, 8, 16, QChar('0')));
    p.setPen(QPen(Qt::lightGray, 1));
  }

  // blocks
  for (const auto& e : entries_) {
    double t = double(e.pc - lo_) / double(span);
    int x = m + int(w * t);
    p.setPen(e.native ? QPen(QColor(0x2e, 0x9e, 0x4f))
                      : QPen(QColor(0xd4, 0x3a, 0x3a)));
    p.setBrush(e.native ? QBrush(QColor(0x9f, 0xe2, 0xb4))
                         : QBrush(QColor(0xf6, 0xc9, 0xc9)));
    p.drawRect(x, 22, 5, height() - 60);
  }

  // legend
  p.setBrush(QBrush(QColor(0x9f, 0xe2, 0xb4)));
  p.setPen(QPen(QColor(0x2e, 0x9e, 0x4f)));
  p.drawRect(m, height() - 16, 10, 10);
  p.drawText(QPoint(m + 16, height() - 7), tr("native"));
  p.setBrush(QBrush(QColor(0xf6, 0xc9, 0xc9)));
  p.setPen(QPen(QColor(0xd4, 0x3a, 0x3a)));
  p.drawRect(m + 90, height() - 16, 10, 10);
  p.drawText(QPoint(m + 106, height() - 7), tr("fallback"));
}

// hover -> reason tooltip (fallback-trigger inspector)
void FallbackViz::mouseMoveEvent(QMouseEvent* e) {
  const int m = 24;
  const double w = width() - 2 * m;
  const quint64 span = hi_ - lo_ + 1;
  if (span == 0) return;
  int best = -1;
  int bestd = 20;
  for (int i = 0; i < int(entries_.size()); i++) {
    double t = double(entries_[i].pc - lo_) / double(span);
    int x = m + int(w * t);
    int d = qAbs(e->pos().x() - x);
    if (d < bestd) { bestd = d; best = i; }
  }
  if (best >= 0) {
    const auto& en = entries_[best];
    QToolTip::showText(e->globalPosition().toPoint(),
                       QString("pc=0x%1\n%2\nreason: %3")
                           .arg(en.pc, 8, 16, QChar('0'))
                           .arg(en.native ? "native" : "fallback")
                           .arg(en.reason));
  }
}
