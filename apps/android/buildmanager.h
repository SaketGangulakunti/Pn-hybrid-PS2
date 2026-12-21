// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef PNUI_BUILDMANAGER_H
#define PNUI_BUILDMANAGER_H

#include <QWidget>

class QLineEdit;
class QPlainTextEdit;
class QProgressBar;

namespace pnui {

// Build / export manager: APK and native-executable packaging from a finished
// recompilation directory (drives the pnrecomp CLI "package" + gradle).
class BuildManager : public QWidget {
  Q_OBJECT
 public:
  explicit BuildManager(QWidget* parent = nullptr);

  void set_recomp_dir(const QString& d) { recomp_->setText(d); }
  void set_manifest(const QJsonObject& m);  // summary label

 private slots:
  void package_apk();
  void package_native();
  void gradle_build();

 private:
  QLineEdit* recomp_ = nullptr;
  QLineEdit* apk_root_ = nullptr;
  QPlainTextEdit* log_ = nullptr;
  QProgressBar* bar_ = nullptr;
  QString binary_name_ = "pn_app";
};

}  // namespace pnui

#endif  // PNUI_BUILDMANAGER_H
