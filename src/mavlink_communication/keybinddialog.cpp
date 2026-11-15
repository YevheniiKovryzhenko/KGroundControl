/****************************************************************************
 *
 *    Copyright (C) 2025  Yevhenii Kovryzhenko. All rights reserved.
 *
 *    This program is free software: you can redistribute it and/or modify
 *    it under the terms of the GNU Affero General Public License as published by
 *    the Free Software Foundation, either version 3 of the License, or
 *    (at your option) any later version.
 *
 *    This program is distributed in the hope that it will be useful,
 *    but WITHOUT ANY WARRANTY; without even the implied warranty of
 *    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *    GNU Affero General Public License Version 3 for more details.
 *
 *    You should have received a copy of the
 *    GNU Affero General Public License Version 3
 *    along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 *    1. Redistributions of source code must retain the above copyright
 *       notice, this list of conditions, and the following disclaimer.
 *    2. Redistributions in binary form must reproduce the above copyright
 *       notice, this list of conditions, and the following disclaimer in
 *       the documentation and/or other materials provided with the
 *       distribution.
 *    3. No ownership or credit shall be claimed by anyone not mentioned in
 *       the above copyright statement.
 *    4. Any redistribution or public use of this software, in whole or in part,
 *       whether standalone or as part of a different project, must remain
 *       under the terms of the GNU Affero General Public License Version 3,
 *       and all distributions in binary form must be accompanied by a copy of
 *       the source code, as stated in the GNU Affero General Public License.
 *
 ****************************************************************************/

#include "mavlink_communication/keybinddialog.h"
#include "ui_keybinddialog.h"

#include <QPushButton>
#include <QKeyEvent>
#include <QCursor>

KeyBindDialog::KeyBindDialog(QWidget *parent)
    : QDialog(parent)
    , ui(new Ui::KeyBindDialog)
{
    ui->setupUi(this);
    setWindowTitle("Bind Input");
    setModal(true);
    connect(ui->buttonBox->button(QDialogButtonBox::Reset), &QAbstractButton::clicked, this, &KeyBindDialog::reset);

    for (auto *button : findChildren<QPushButton *>()) {
        button->setAutoDefault(false);
        button->setDefault(false);
    }
    auto *inputs = ButtonInputs::instance();
    if (!inputs->beginCapture(this)) {
        QTimer::singleShot(0, this, &QDialog::reject);
    }
    connect(inputs, &ButtonInputs::pressed, this, [this](const ButtonInput &input) {
        if (!isVisible() || selected_.valid()) return;
        // Dialog controls must remain clickable without rebinding to the OK click.
        if (input.kind == ButtonInput::Mouse && frameGeometry().contains(QCursor::pos())) return;
        selected_ = input;
        ui->txt_key->setText(input.label);
        ui->buttonBox->button(QDialogButtonBox::Ok)->setVisible(true);
    });
    qApp->installEventFilter(this);
    ui->buttonBox->button(QDialogButtonBox::Reset)->click();
}

KeyBindDialog::~KeyBindDialog()
{
    ButtonInputs::instance()->endCapture(this);
    delete ui;    
}

bool KeyBindDialog::eventFilter(QObject *object, QEvent *event)
{
    // SDL/native input captures the key; prevent Qt dialog shortcuts consuming it.
    if (isVisible() && ButtonInputs::instance()->globalKeyboardAvailable() &&
        (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease)) {
        auto *widget = qobject_cast<QWidget *>(object);
        if (widget && (widget == this || isAncestorOf(widget))) return true;
    }
    return QDialog::eventFilter(object, event);
}

void KeyBindDialog::accept(void)
{
    if (!selected_.valid()) return;
    emit inputSelected(selected_);
    QDialog::accept();
}

void KeyBindDialog::done(int result)
{
    ButtonInputs::instance()->endCapture(this);
    QDialog::done(result);
}

void KeyBindDialog::reset(void)
{
    static const QString def_txt_key = "Press a key, mouse or controller button";
    ui->txt_key->setText(def_txt_key);
    selected_ = {};
    ui->buttonBox->button(QDialogButtonBox::Ok)->setVisible(false);
}

