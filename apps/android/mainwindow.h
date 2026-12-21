// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef PNUI_MAINWINDOW_H
#define PNUI_MAINWINDOW_H

#include <QMainWindow>

class QTabWidget;
class QLabel;
class QTableWidget;
class QPlainTextEdit;
class QTreeWidget;
class QProgressBar;
class QLineEdit;
class QComboBox;

namespace pnui {
class PnProc;
class DbBrowser;
class FallbackViz;
class BuildManager;
class NewProjectWizard;
}  // namespace pnui

// The main window hosts the eight required GUI features:
//  1. project creation wizard     5. Vulkan renderer preview (target app)
//  2. ROM analysis dashboard      6. compatibility DB browser
//  3. recompilation progress      7. translation heuristics settings
//  4. fallback-trigger visualizer 8. build/export manager
class MainWindow : public QMainWindow {
  Q_OBJECT
 public:
  MainWindow();

  void open_project(const QString& binary_path);
  void open_db(const QString& db_path);

 private slots:
  void new_project_wizard();
  void analyze_current();
  void recomp_current();
  void stage(const QString& msg);
  void json_ready(const class QJsonObject& manifest);
  void cli_finished(bool ok, const QString& summary);

 private:
  QWidget* make_dashboard();
  QWidget* make_recomp_page();
  QWidget* make_viz_page();
  QWidget* make_settings_page();
  void rebuild_viz_from_manifest(const class QJsonObject& manifest);
  void populate_stats(const class QJsonObject& manifest);

  // project state
  QLineEdit* in_path_ = nullptr;
  QComboBox* profile_box_ = nullptr;
  QLineEdit* out_dir_ = nullptr;

  // dashboard
  QLabel* d_name_ = nullptr, * d_sha_ = nullptr, * d_entry_ = nullptr;
  QLabel* d_stats_ = nullptr;
  QTreeWidget* d_segments_ = nullptr;
  QTableWidget* d_blocks_ = nullptr;

  // recomp page
  QProgressBar* r_progress_ = nullptr;
  QPlainTextEdit* r_log_ = nullptr;

  // fallback visualizer
  pnui::FallbackViz* viz_ = nullptr;
  QTreeWidget* viz_reasons_ = nullptr;

  pnui::DbBrowser* db_ = nullptr;
  pnui::BuildManager* buildm_ = nullptr;
  pnui::PnProc* cli_ = nullptr;
  class QJsonObject last_manifest_;
  QString last_outdir_;
};

#endif  // PNUI_MAINWINDOW_H
