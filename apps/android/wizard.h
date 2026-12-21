// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef PNUI_WIZARD_H
#define PNUI_WIZARD_H

#include <QWizard>

class QLineEdit;
class QComboBox;
class QCheckBox;

namespace pnui {

// Project creation wizard: binary -> profile -> output -> cores.
class NewProjectWizard : public QWizard {
  Q_OBJECT
 public:
  explicit NewProjectWizard(QWidget* parent = nullptr);

  QString binary_path() const;
  QString profile() const;
  QString output_dir() const;

 private:
  QLineEdit* binary_ = nullptr;
  QComboBox* profile_ = nullptr;
  QLineEdit* out_ = nullptr;
  QCheckBox* play_core_ = nullptr;
};

}  // namespace pnui

#endif  // PNUI_WIZARD_H
