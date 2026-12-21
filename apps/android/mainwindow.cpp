// SPDX-License-Identifier: GPL-3.0-or-later
#include "mainwindow.h"

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonObject>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "buildmanager.h"
#include "dbbrowser.h"
#include "fallbackviz.h"
#include "pnproc.h"
#include "wizard.h"

using namespace pnui;

MainWindow::MainWindow() {
  setWindowTitle(tr("pn-hybrid - PS2 EE static recompiler + emulator"));
  resize(1280, 800);

  auto* tabs = new QTabWidget(this);
  tabs->addTab(make_dashboard(), tr("Analysis dashboard"));
  tabs->addTab(make_recomp_page(), tr("Recompilation"));
  tabs->addTab(make_viz_page(), tr("Fallback triggers"));
  tabs->addTab(make_settings_page(), tr("Heuristics"));
  db_ = new DbBrowser(this);
  tabs->addTab(db_, tr("Compatibility DB"));
  buildm_ = new BuildManager(this);
  tabs->addTab(buildm_, tr("Build / export"));
  setCentralWidget(tabs);

  // menu
  QMenu* file = menuBar()->addMenu(tr("&Project"));
  QAction* newprj = file->addAction(tr("&New project..."));
  connect(newprj, &QAction::triggered, this, &MainWindow::new_project_wizard);
  QAction* open = file->addAction(tr("&Open binary..."));
  connect(open, &QAction::triggered, this, [this] {
    QString p = QFileDialog::getOpenFileName(
        this, tr("Open PS2 binary"), QString(),
        tr("PS2 binaries (*.elf *.ELF *.iso *.ISO *.bin *.BIN);;All files (*)"));
    if (!p.isEmpty()) open_project(p);
  });
  QAction* opendb = file->addAction(tr("Open compatibility &DB..."));
  connect(opendb, &QAction::triggered, this, [this] {
    QString p = QFileDialog::getOpenFileName(this, tr("Open DB"), QString(),
                                             tr("SQLite (*.sqlite *.db)"));
    if (!p.isEmpty()) open_db(p);
  });
  file->addSeparator();
  QAction* quit = file->addAction(tr("E&xit"));
  connect(quit, &QAction::triggered, qApp, &QApplication::quit);

  QMenu* run = menuBar()->addMenu(tr("&Run"));
  QAction* an = run->addAction(tr("&Analyze"));
  connect(an, &QAction::triggered, this, &MainWindow::analyze_current);
  QAction* rc = run->addAction(tr("&Recompile"));
  connect(rc, &QAction::triggered, this, &MainWindow::recomp_current);

  cli_ = new PnProc(this);
  connect(cli_, &PnProc::stage, this, &MainWindow::stage);
  connect(cli_, &PnProc::json_ready, this, &MainWindow::json_ready);
  connect(cli_, &PnProc::finished, this, &MainWindow::cli_finished);

  statusBar()->showMessage(tr("ready - create a project to begin"));
}

void MainWindow::open_db(const QString& p) { db_->open_db(p); }

void MainWindow::open_project(const QString& p) {
  in_path_->setText(p);
  QFileInfo fi(p);
  out_dir_->setText(QDir::homePath() + "/pn-projects/" + fi.completeBaseName());
  analyze_current();
}

void MainWindow::new_project_wizard() {
  NewProjectWizard w(this);
  if (w.exec() == QDialog::Accepted) {
    in_path_->setText(w.binary_path());
    profile_box_->setCurrentText(w.profile());
    out_dir_->setText(w.output_dir());
    analyze_current();
  }
}

QWidget* MainWindow::make_dashboard() {
  auto* w = new QWidget(this);
  auto* outer = new QVBoxLayout(w);

  auto* top = new QFormLayout();
  in_path_ = new QLineEdit();
  auto* browse = new QPushButton(tr("..."));
  connect(browse, &QPushButton::clicked, this, [this] {
    QString p = QFileDialog::getOpenFileName(this, tr("Select PS2 binary"));
    if (!p.isEmpty()) in_path_->setText(p);
  });
  auto* in_row = new QHBoxLayout();
  in_row->addWidget(in_path_, 1);
  in_row->addWidget(browse);
  top->addRow(tr("Input binary:"), in_row);

  profile_box_ = new QComboBox();
  profile_box_->addItems({tr("research"), tr("compat"), tr("max-native")});
  top->addRow(tr("Translation profile:"), profile_box_);

  auto* an_btn = new QPushButton(tr("Analyze"));
  auto* rc_btn = new QPushButton(tr("Recompile"));
  connect(an_btn, &QPushButton::clicked, this, &MainWindow::analyze_current);
  connect(rc_btn, &QPushButton::clicked, this, &MainWindow::recomp_current);
  auto* btns = new QHBoxLayout();
  btns->addWidget(an_btn);
  btns->addWidget(rc_btn);
  btns->addStretch(1);
  top->addRow(QString(), btns);
  outer->addLayout(top);

  d_name_ = new QLabel(tr("(no project)"));
  d_sha_ = new QLabel("-");
  d_entry_ = new QLabel("-");
  d_stats_ = new QLabel("-");
  auto* idf = new QFormLayout();
  idf->addRow(tr("Binary:"), d_name_);
  idf->addRow(tr("SHA-256:"), d_sha_);
  idf->addRow(tr("Entry:"), d_entry_);
  idf->addRow(tr("Coverage:"), d_stats_);
  outer->addLayout(idf);

  auto* split = new QSplitter(Qt::Vertical, w);
  d_segments_ = new QTreeWidget(split);
  d_segments_->setHeaderLabels({tr("segment"), tr("va"), tr("size"),
                                 tr("R"), tr("W"), tr("X")});
  split->addWidget(d_segments_);

  d_blocks_ = new QTableWidget(split);
  d_blocks_->setColumnCount(6);
  d_blocks_->setHorizontalHeaderLabels(
      {tr("pc"), tr("kind"), tr("reason"), tr("instrs"), tr("taken"),
       tr("fallthrough")});
  d_blocks_->horizontalHeader()->setStretchLastSection(true);
  d_blocks_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  split->addWidget(d_blocks_);
  outer->addWidget(split, 1);
  return w;
}

QWidget* MainWindow::make_recomp_page() {
  auto* w = new QWidget(this);
  auto* v = new QVBoxLayout(w);
  out_dir_ = new QLineEdit(QDir::homePath() + "/pn-projects/out");
  auto* f = new QFormLayout();
  f->addRow(tr("Output directory:"), out_dir_);
  v->addLayout(f);
  r_progress_ = new QProgressBar();
  r_progress_->setRange(0, 0);
  v->addWidget(r_progress_);
  r_log_ = new QPlainTextEdit();
  r_log_->setReadOnly(true);
  v->addWidget(r_log_, 1);
  return w;
}

QWidget* MainWindow::make_viz_page() {
  auto* w = new QWidget(this);
  auto* v = new QVBoxLayout(w);
  v->addWidget(new QLabel(
      tr("Native blocks are green, fallback blocks are red. Hover a block "
         "for its reason. Reasons come from the analysis manifest.")));
  viz_ = new FallbackViz(w);
  v->addWidget(viz_, 1);
  viz_reasons_ = new QTreeWidget(w);
  viz_reasons_->setHeaderLabels({tr("reason"), tr("blocks")});
  viz_reasons_->setMaximumHeight(180);
  v->addWidget(viz_reasons_);
  return w;
}

QWidget* MainWindow::make_settings_page() {
  auto* w = new QWidget(this);
  auto* f = new QFormLayout(w);
  auto* note = new QLabel(tr(
      "Translation heuristics are selected through the profile used by the "
      "pipeline:\n"
      "  research   - native unless an instruction is unsupported\n"
      "  compat     - additionally demotes code-store and indirect-heavy "
      "blocks to fallback\n"
      "  max-native - never demotes on heuristics (experimental)\n"
      "Thresholds live in recomp/src/analysis.cpp and are part of the "
      "reproducible pipeline; changing them is a code change by design."));
  note->setTextFormat(Qt::PlainText);
  f->addRow(note);
  auto* cli = new QLineEdit(cli_->cli_path());
  auto* pick = new QPushButton(tr("..."));
  connect(pick, &QPushButton::clicked, this, [this, cli] {
    QString p = QFileDialog::getOpenFileName(this, tr("pnrecomp CLI"));
    if (!p.isEmpty()) { cli_->set_cli_path(p); cli->setText(p); }
  });
  auto* row = new QHBoxLayout();
  row->addWidget(cli, 1);
  row->addWidget(pick);
  f->addRow(tr("pnrecomp CLI:"), row);
  return w;
}

void MainWindow::analyze_current() {
  if (in_path_->text().isEmpty()) return;
  cli_->analyze(in_path_->text(), profile_box_->currentText());
  r_progress_->setVisible(true);
  statusBar()->showMessage(tr("analyzing..."));
}

void MainWindow::recomp_current() {
  if (in_path_->text().isEmpty()) return;
  last_outdir_ = out_dir_->text();
  QDir().mkpath(last_outdir_);
  buildm_->set_recomp_dir(last_outdir_);
  cli_->recomp(in_path_->text(), last_outdir_, profile_box_->currentText());
  r_progress_->setVisible(true);
  statusBar()->showMessage(tr("recompiling..."));
}

void MainWindow::stage(const QString& m) {
  r_log_->appendPlainText(m.trimmed());
}

void MainWindow::json_ready(const QJsonObject& m) {
  last_manifest_ = m;
  populate_stats(m);
  rebuild_viz_from_manifest(m);
  buildm_->set_manifest(m);
}

void MainWindow::populate_stats(const QJsonObject& m) {
  const QJsonObject in = m.value("input").toObject();
  const QJsonObject stats = m.value("stats").toObject();
  d_name_->setText(in.value("name").toString());
  d_sha_->setText(in.value("sha256").toString());
  d_entry_->setText("0x" + QString::number(in.value("entry").toDouble(), 16));
  d_stats_->setText(
      QString("%1 blocks (%2 native / %3 fallback), %4% instructions native")
          .arg(stats.value("blocks_total").toDouble())
          .arg(stats.value("blocks_native").toDouble())
          .arg(stats.value("blocks_fallback").toDouble())
          .arg(stats.value("native_instr_pct").toDouble(), 0, 'f', 2));

  d_segments_->clear();
  const QJsonArray segs = in.value("segments").toArray();
  for (const auto& sv : segs) {
    const QJsonObject s = sv.toObject();
    auto* it = new QTreeWidgetItem(d_segments_);
    it->setText(0, s.value("kind").toString());
    it->setText(1, "0x" + QString::number(s.value("va").toDouble(), 16));
    it->setText(2, QString::number(s.value("size").toDouble()));
    it->setText(3, s.value("read").toBool() ? "r" : "-");
    it->setText(4, s.value("write").toBool() ? "w" : "-");
    it->setText(5, s.value("exec").toBool() ? "x" : "-");
  }

  d_blocks_->setRowCount(0);
  const QJsonArray blocks = m.value("blocks").toArray();
  d_blocks_->setRowCount(blocks.size());
  int row = 0;
  for (const auto& bv : blocks) {
    const QJsonObject b = bv.toObject();
    auto set = [&](int col, const QString& t) {
      d_blocks_->setItem(row, col, new QTableWidgetItem(t));
    };
    set(0, "0x" + QString::number(b.value("pc").toDouble(), 16));
    set(1, b.value("kind").toString());
    set(2, b.value("reason").toString("-"));
    set(3, QString::number(b.value("ninstr").toDouble()));
    set(4, b.value("taken").toDouble()
                ? "0x" + QString::number(b.value("taken").toDouble(), 16)
                : "-");
    set(5, b.value("fallthrough").toDouble()
                ? "0x" + QString::number(b.value("fallthrough").toDouble(), 16)
                : "-");
    row++;
  }
}

void MainWindow::rebuild_viz_from_manifest(const QJsonObject& m) {
  viz_->clear();
  viz_reasons_->clear();
  quint64 lo = ~0ull, hi = 0;
  const QJsonArray blocks = m.value("blocks").toArray();
  for (const auto& bv : blocks) {
    const QJsonObject b = bv.toObject();
    viz_->add_block(b.value("pc").toDouble(),
                    b.value("kind").toString() == "native",
                    b.value("reason").toString("-"));
    lo = qMin<quint64>(lo, quint64(b.value("pc").toDouble()));
    hi = qMax<quint64>(hi, quint64(b.value("pc").toDouble()));
  }
  const QJsonObject reasons = m.value("fallback_reasons").toObject();
  for (auto it = reasons.begin(); it != reasons.end(); ++it) {
    auto* item = new QTreeWidgetItem(viz_reasons_);
    item->setText(0, it.key());
    item->setText(1, QString::number(it.value().toDouble()));
  }
  viz_->set_range(lo, hi);
  viz_->update();
}

void MainWindow::cli_finished(bool ok, const QString& summary) {
  r_progress_->setVisible(false);
  statusBar()->showMessage(ok ? tr("done: %1").arg(summary)
                               : tr("failed: %1").arg(summary));
}
