/****************************************************************************
 *
 *    Copyright (C) 2026  Yevhenii Kovryzhenko. All rights reserved.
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

#include "plot/plot_overlay.h"
#include "plot/plot_canvas.h"

#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHoverEvent>
#include <QImageWriter>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPropertyAnimation>
#include <QSettings>
#include <QShortcut>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QThread>
#include <QToolButton>
#include <memory>

namespace
{
enum class Glyph { Play, Pause, Fit, Reset, Camera, Settings, Pin };

// Draw at double resolution for high-DPI displays. The dark translucent
// backdrop keeps the controls legible on arbitrary plot backgrounds.
QIcon iconFor(Glyph glyph)
{
    QPixmap image(40, 40);
    image.setDevicePixelRatio(2);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(Qt::white, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    switch (glyph) {
    case Glyph::Play:
        p.setBrush(Qt::white);
        p.drawPolygon(QPolygon{{6, 4}, {16, 10}, {6, 16}});
        break;
    case Glyph::Pause:
        for (int x : {5, 12})
            p.fillRect(x, 4, 3, 12, Qt::white);
        break;
    case Glyph::Fit:
        p.translate(10, 10);
        for (int i = 0; i < 4; ++i) {
            p.drawPolyline(QPolygon{{-7, -3}, {-7, -7}, {-3, -7}});
            p.rotate(90);
        }
        p.drawEllipse(QPoint(0, 0), 2, 2);
        break;
    case Glyph::Reset:
        p.drawArc(3, 3, 14, 14, 140 * 16, -290 * 16);
        p.drawPolyline(QPolygon{{4, 2}, {4, 7}, {9, 7}});
        break;
    case Glyph::Camera:
        p.drawPolygon(QPolygon{{2, 6}, {6, 6}, {8, 3}, {12, 3}, {14, 6}, {18, 6}, {18, 16}, {2, 16}});
        p.drawEllipse(QPoint(10, 11), 3, 3);
        break;
    case Glyph::Settings:
        p.translate(10, 10);
        p.drawEllipse(QPoint(0, 0), 6, 6);
        p.drawEllipse(QPoint(0, 0), 2, 2);
        for (int i = 0; i < 8; ++i) {
            p.drawLine(0, -6, 0, -8);
            p.rotate(45);
        }
        break;
    case Glyph::Pin:
        p.translate(10, 10);
        p.rotate(35);
        p.drawPolygon(QPolygon{{-4, -7}, {4, -7}, {3, -5}, {3, 0}, {6, 2}, {-6, 2}, {-3, 0}, {-3, -5}});
        p.drawLine(0, 2, 0, 9);
        break;
    }
    return QIcon(image);
}
} // namespace

PlotOverlay::PlotOverlay(PlotCanvas *canvas) : QFrame(canvas), canvas_(canvas)
{
    setObjectName("plotOverlay");
    setStyleSheet("QFrame#plotOverlay { background: rgba(24,28,34,195); border-radius: 6px; }"
                  "QToolButton { background: transparent; border: none; border-radius: 4px; }"
                  "QToolButton:hover { background: rgba(255,255,255,55); }"
                  "QToolButton:checked, QToolButton:pressed { background: #2468a9; }");
    auto *row = new QVBoxLayout(this);
    row->setContentsMargins(4, 4, 4, 4);
    row->setSpacing(2);
    auto button = [&](Glyph glyph, const QString &label) {
        auto *b = new QToolButton(this);
        b->setFixedSize(30, 30);
        b->setIconSize({20, 20});
        b->setIcon(iconFor(glyph));
        b->setToolTip(label);
        b->setAccessibleName(label);
        b->setFocusPolicy(Qt::NoFocus);
        row->addWidget(b);
        return b;
    };
    auto *pause = button(Glyph::Pause, tr("Pause plot"));
    pause->setCheckable(true);
    connect(pause, &QToolButton::toggled, this, [this, pause](bool paused) {
        pause->setIcon(iconFor(paused ? Glyph::Play : Glyph::Pause));
        pause->setToolTip(paused ? tr("Resume plot") : tr("Pause plot"));
        pause->setAccessibleName(pause->toolTip());
        emit pauseChanged(paused);
    });
    fit_ = button(Glyph::Fit, tr("Fit visible data"));
    connect(fit_, &QToolButton::clicked, canvas, &PlotCanvas::fitView);
    reset_ = button(Glyph::Reset, tr("Reset camera"));
    connect(reset_, &QToolButton::clicked, this, &PlotOverlay::resetCamera);
    save_ = button(
        Glyph::Camera,
        tr("Save plot image (%1)").arg(QKeySequence(QKeySequence::Save).toString(QKeySequence::NativeText)));
    connect(save_, &QToolButton::clicked, this, &PlotOverlay::saveImage);
    new QShortcut(QKeySequence::Save, canvas, [this] { saveImage(); });
    auto *settings = button(Glyph::Settings, tr("Show or hide plot settings"));
    connect(settings, &QToolButton::clicked, this, &PlotOverlay::toggleSidebar);
    pin_ = button(Glyph::Pin, tr("Keep controls visible"));
    pin_->setCheckable(true);
    pin_->setChecked(true);
    connect(pin_, &QToolButton::toggled, this, [this] {
        reveal(underMouse());
    });

    slide_ = new QPropertyAnimation(this, "pos", this);
    slide_->setDuration(145);
    slide_->setEasingCurve(QEasingCurve::OutCubic);
    canvas->setAttribute(Qt::WA_Hover);
    canvas->installEventFilter(this);
    adjustSize();
    revealed_ = pin_->isChecked();
    alignToCanvas();
}

PlotOverlay::~PlotOverlay()
{
    if (writer_)
        writer_->wait();
}

void PlotOverlay::set3D(bool active)
{
    reset_->setVisible(active);
    fit_->setToolTip(active ? tr("Center and fit scene") : tr("Fit Y axis to visible data"));
    fit_->setAccessibleName(fit_->toolTip());
    adjustSize();
    alignToCanvas();
}

void PlotOverlay::alignToCanvas()
{
    // A splitter drag can resize the canvas mid-slide. Discard the old end
    // point rather than animating through the plot on every resize.
    slide_->stop();
    move(canvas_->width() - (revealed_ ? width() + 8 : 0), (canvas_->height() - height()) / 2);
}

void PlotOverlay::reveal(bool nearby)
{
    const bool show = nearby || pin_->isChecked();
    if (show == revealed_) return;
    revealed_ = show;
    const QPoint target(canvas_->width() - (show ? width() + 8 : 0), y());
    slide_->stop();
    slide_->setStartValue(pos());
    slide_->setEndValue(target);
    slide_->start();
}

bool PlotOverlay::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == canvas_) {
        if (event->type() == QEvent::Resize) {
            alignToCanvas();
        } else if (event->type() == QEvent::HoverMove || event->type() == QEvent::HoverEnter) {
            const auto *hover = static_cast<QHoverEvent *>(event);
            const auto pos = hover->position();
            reveal(pos.x() >= canvas_->width() - width() - 24 &&
                   qAbs(pos.y() - canvas_->height() / 2.0) <= height() / 2.0 + 20);
        } else if (event->type() == QEvent::HoverLeave) {
            reveal(false);
        }
    }
    return false;
}

void PlotOverlay::buildExportSettings(QWidget *panel)
{
    auto *form = new QFormLayout(panel);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form->setVerticalSpacing(10);
    QSettings settings;
    format_ = new QComboBox(panel);
    const auto available = QImageWriter::supportedImageFormats();
    for (const QByteArray type : {QByteArray("png"), QByteArray("jpeg"), QByteArray("bmp")})
        if (available.contains(type))
            format_->addItem(QString::fromLatin1(type.toUpper()), type);
    format_->setCurrentText(settings.value("plot/imageFormat", "PNG").toString());
    form->addRow(tr("File type"), format_);
    dpi_ = new QSpinBox(panel);
    dpi_->setRange(72, 600);
    dpi_->setSuffix(tr(" dpi"));
    dpi_->setValue(settings.value("plot/imageDpi", 96).toInt());
    dpi_->setToolTip(tr("96 dpi saves at canvas size. Higher values render more pixels."));
    form->addRow(tr("Resolution"), dpi_);
    auto *path = new QHBoxLayout;
    folder_ = new QLineEdit(panel);
    folder_->setReadOnly(true);
    folder_->setText(
        settings.value("plot/imageFolder", QStandardPaths::writableLocation(QStandardPaths::PicturesLocation))
            .toString());
    folder_->setToolTip(folder_->text());
    auto *browse = new QToolButton(panel);
    browse->setText(tr("Browse…"));
    path->addWidget(folder_, 1);
    path->addWidget(browse);
    form->addRow(tr("Folder"), path);
    connect(browse, &QToolButton::clicked, this, [this] {
        const auto path = QFileDialog::getExistingDirectory(this, tr("Save plot images in"), folder_->text());
        if (path.isEmpty())
            return;
        folder_->setText(path);
        folder_->setToolTip(path);
        QSettings().setValue("plot/imageFolder", path);
    });
    connect(format_, &QComboBox::currentTextChanged, this,
            [](const QString &type) { QSettings().setValue("plot/imageFormat", type); });
    connect(dpi_, &QSpinBox::valueChanged, this, [](int dpi) { QSettings().setValue("plot/imageDpi", dpi); });
    auto *save = new QToolButton(panel);
    save->setText(tr("Save image"));
    form->addRow(save);
    connect(save, &QToolButton::clicked, this, &PlotOverlay::saveImage);
    saveInSettings_ = save;
}

void PlotOverlay::saveImage()
{
    if (writer_)
        return;
    const int dpi = dpi_->value();
    const QSize size = canvas_->size() * (dpi / 96.0);
    // Limit the temporary raster to 256 MiB, including on very large displays.
    if (qint64(size.width()) * size.height() > 64 * 1024 * 1024) {
        emit statusChanged(tr("Image too large. Reduce the DPI or window size."));
        return;
    }
    QImage image(size, QImage::Format_RGB32);
    if (image.isNull()) {
        emit statusChanged(tr("Unable to allocate the plot image."));
        return;
    }
    // Render directly at output resolution, excluding child widgets (the toolbar).
    QPainter painter(&image);
    painter.scale(dpi / 96.0, dpi / 96.0);
    canvas_->render(&painter, {}, {}, QWidget::DrawWindowBackground);
    painter.end();
    image.setDotsPerMeterX(qRound(dpi / 0.0254));
    image.setDotsPerMeterY(image.dotsPerMeterX());
    const auto folder = folder_->text();
    const auto type = format_->currentData().toByteArray();
    const auto name =
        QStringLiteral("Plot-%1-%2-XXXXXX.%3")
            .arg(reset_->isHidden() ? "2D" : "3D", QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss"),
                 QString::fromLatin1(type));
    save_->setEnabled(false);
    saveInSettings_->setEnabled(false);
    emit statusChanged(tr("Saving image…"));
    // Only the render touches widgets. Compression and disk I/O run off the GUI thread.
    auto result = std::make_shared<QString>();
    writer_ = QThread::create([image, folder, name, type, result] {
        if (folder.isEmpty() || !QDir().mkpath(folder)) {
            *result = tr("Cannot create image folder %1").arg(folder);
            return;
        }
        QTemporaryFile file(QDir(folder).filePath(name));
        if (!file.open()) {
            *result = tr("Cannot save image — %1").arg(file.errorString());
            return;
        }
        QImageWriter encoder(&file, type);
        if (!encoder.write(image) || !file.flush()) {
            *result = tr("Cannot save image — %1")
                          .arg(file.error() == QFile::NoError ? encoder.errorString() : file.errorString());
            return;
        }
        file.setAutoRemove(false);
        *result = tr("Saved %1").arg(QDir::toNativeSeparators(file.fileName()));
    });
    writer_->setParent(this);
    connect(writer_, &QThread::finished, this, [this, result] {
        writer_->deleteLater();
        writer_ = nullptr;
        save_->setEnabled(true);
        saveInSettings_->setEnabled(true);
        emit statusChanged(*result);
    });
    writer_->start();
}
