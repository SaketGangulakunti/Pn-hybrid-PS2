// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef PNUI_DBBROWSER_H
#define PNUI_DBBROWSER_H

#include <QWidget>

class QTableView;
class QSqlQueryModel;
class QPushButton;

namespace pnui {

// Compatibility-database browser (bbots + analyses + runs).
class DbBrowser : public QWidget {
  Q_OBJECT
 public:
  explicit DbBrowser(QWidget* parent = nullptr);

 public slots:
  void open_db(const QString& path);
  void refresh();
  void export_markdown();

 private:
  QString db_path_;
  QTableView* table_ = nullptr;
  QSqlQueryModel* model_ = nullptr;
  QPushButton* btn_export_ = nullptr;
};

}  // namespace pnui

#endif  // PNUI_DBBROWSER_H
