// SPDX-License-Identifier: GPL-3.0-or-later
#include "dbbrowser.h"

#include <QFile>
#include <QFileDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlQueryModel>
#include <QTableView>
#include <QVBoxLayout>

using namespace pnui;

DbBrowser::DbBrowser(QWidget* parent) : QWidget(parent) {
  auto* v = new QVBoxLayout(this);
  auto* row = new QHBoxLayout();
  auto* open = new QPushButton(tr("Open DB..."), this);
  connect(open, &QPushButton::clicked, this, [this] {
    QString p = QFileDialog::getOpenFileName(this, tr("Open compatibility DB"),
                                             QString(), tr("SQLite (*.sqlite *.db)"));
    if (!p.isEmpty()) open_db(p);
  });
  auto* refresh_btn = new QPushButton(tr("Refresh"), this);
  connect(refresh_btn, &QPushButton::clicked, this, &DbBrowser::refresh);
  btn_export_ = new QPushButton(tr("Export report (md)..."), this);
  connect(btn_export_, &QPushButton::clicked, this, &DbBrowser::export_markdown);
  row->addWidget(open);
  row->addWidget(refresh_btn);
  row->addWidget(btn_export_);
  row->addStretch(1);
  v->addLayout(row);

  table_ = new QTableView(this);
  table_->horizontalHeader()->setStretchLastSection(true);
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  v->addWidget(table_, 1);
}

void DbBrowser::open_db(const QString& path) {
  db_path_ = path;
  QSqlDatabase db = QSqlDatabase::database("pnui", false);
  if (db.isValid()) db.close();
  db = QSqlDatabase::addDatabase("QSQLITE", "pnui");
  db.setDatabaseName(path);
  if (!db.open()) {
    QMessageBox::warning(this, tr("compat DB"),
                         tr("cannot open: %1").arg(db.lastError().text()));
    return;
  }
  refresh();
}

void DbBrowser::refresh() {
  QSqlDatabase db = QSqlDatabase::database("pnui", false);
  if (!db.isOpen()) return;
  delete model_;
  model_ = new QSqlQueryModel(this);
  // bbots overview: what booted, with coverage columns
  model_->setQuery(
      "SELECT b.name AS binary, t.boot_status AS status, "
      "       t.ee_coverage AS ee_native_pct, t.vu_coverage AS vu_pct, "
      "       t.fallback_rate AS fb_rate, t.gs_notes AS gs, "
      "       t.dma_patterns AS dma "
      "FROM bbots t JOIN binaries b ON b.id = t.binary_id "
      "ORDER BY b.name",
      db);
  table_->setModel(model_);
}

void DbBrowser::export_markdown() {
  if (db_path_.isEmpty()) {
    QMessageBox::information(this, tr("export"), tr("open a DB first"));
    return;
  }
  QString out = QFileDialog::getSaveFileName(this, tr("Export report"),
                                             "pn-compat-report.md",
                                             tr("Markdown (*.md)"));
  if (out.isEmpty()) return;
  QSqlDatabase db = QSqlDatabase::database("pnui", false);
  QString md = "# pn-hybrid compatibility export\n\n"
               "Structural and behavioral metadata only; no copyrighted "
               "content.\n\n";
  QSqlQuery q(db);
  q.exec("SELECT b.name, t.boot_status, t.ee_coverage, t.vu_coverage, "
         "t.fallback_rate, t.gs_notes, t.dma_patterns "
         "FROM bbots t JOIN binaries b ON b.id = t.binary_id ORDER BY b.name");
  md += "| binary | status | EE % | VU % | fb rate | GS notes | DMA |\n"
        "|---|---|---|---|---|---|---|\n";
  while (q.next()) {
    md += QString("| %1 | %2 | %3 | %4 | %5 | %6 | %7 |\n")
              .arg(q.value(0).toString(), q.value(1).toString())
              .arg(q.value(2).toDouble(), 0, 'f', 1)
              .arg(q.value(3).toDouble(), 0, 'f', 1)
              .arg(q.value(4).toDouble(), 0, 'f', 4)
              .arg(q.value(5).toString(), q.value(6).toString());
  }
  QFile(out).open(QIODevice::WriteOnly);
  QFile f(out);
  if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    f.write(md.toUtf8());
    QMessageBox::information(this, tr("export"), tr("wrote %1").arg(out));
  }
}
