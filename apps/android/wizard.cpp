// SPDX-License-Identifier: GPL-3.0-or-later
#include "wizard.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>

using namespace pnui;

NewProjectWizard::NewProjectWizard(QWidget* parent) : QWizard(parent) {
  setWindowTitle(tr("New pn-hybrid project"));
  setOption(QWizard::NoBackButtonOnStartPage);

  // page 1: input binary (must be legally obtained by the user)
  auto* p1 = new QWizardPage(this);
  p1->setTitle(tr("Input"));
  p1->setSubTitle(tr("Select a PS2 binary you legally obtained. "
                     "No game content is redistributed by this tool."));
  auto* f1 = new QFormLayout(p1);
  binary_ = new QLineEdit(p1);
  auto* pick = new QPushButton(tr("Browse..."), p1);
  connect(pick, &QPushButton::clicked, this, [this] {
    QString p = QFileDialog::getOpenFileName(
        this, tr("Select PS2 binary or disc image"), QString(),
        tr("PS2 inputs (*.elf *.ELF *.iso *.ISO *.bin *.BIN *.img *.IMG "
           "*.mdf *.MDF *.nrg *.NRG *.gz *.GZ *.cue *.CUE);;"
           "PS2 disc images (*.iso *.ISO *.img *.IMG *.mdf *.MDF *.nrg *.NRG "
           "*.gz *.GZ *.cue *.CUE);;"
           "PS2 executables (*.elf *.ELF *.bin *.BIN);;All files (*)"));
    if (!p.isEmpty()) binary_->setText(p);
  });
  auto* row = new QHBoxLayout();
  row->addWidget(binary_, 1);
  row->addWidget(pick);
  f1->addRow(tr("Binary:"), row);
  p1->registerField("binary*", binary_);
  addPage(p1);

  // page 2: profile + output
  auto* p2 = new QWizardPage(this);
  p2->setTitle(tr("Translation profile"));
  p2->setSubTitle(tr("The profile controls the native/fallback heuristics."));
  auto* f2 = new QFormLayout(p2);
  profile_ = new QComboBox(p2);
  profile_->addItems({tr("research (native unless forced)"),
                      tr("compat (conservative demotion)"),
                      tr("max-native (experimental)")});
  f2->addRow(tr("Profile:"), profile_);
  out_ = new QLineEdit(QDir::homePath() + "/pn-projects/out", p2);
  f2->addRow(tr("Output directory:"), out_);
  addPage(p2);

  // page 3: fallback core selection
  auto* p3 = new QWizardPage(this);
  p3->setTitle(tr("Fallback core"));
  p3->setSubTitle(tr(
      "Choose the open-source core used for non-recompiled regions."));
  auto* v3 = new QVBoxLayout(p3);
  play_core_ = new QCheckBox(tr("Play! core (GPL-3.0, user-sourced)"), p3);
  play_core_->setChecked(true);
  v3->addWidget(play_core_);
  v3->addWidget(new QLabel(tr(
      "The built-in reference interpreter is always available as a fallback; "
      "Play! additionally provides GS/VU/IOP/SPU2 modules and BIOS-free boot."),
      p3));
  addPage(p3);
}

QString NewProjectWizard::binary_path() const { return binary_->text(); }
QString NewProjectWizard::profile() const {
  switch (profile_->currentIndex()) {
    case 1:  return "compat";
    case 2:  return "max-native";
    default: return "research";
  }
}
QString NewProjectWizard::output_dir() const { return out_->text(); }
