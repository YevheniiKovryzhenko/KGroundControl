/****************************************************************************
 *
 *    Copyright (C) 2025-2026  Yevhenii Kovryzhenko. All rights reserved.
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

#ifdef KGC_GNOME_SETTINGS
#include <gio/gio.h>
#endif
#include "general/widget_helpers.h"

#include <QCloseEvent>
#include <QStackedWidget>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <utility>
#include <QHeaderView>
#include <QMouseEvent>
#include <QTabBar>
#include <QTabWidget>
#include <QApplication>
#include <QComboBox>
#include <QSettings>
#include <QStyleHints>
#include <QTreeWidget>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QStyle>
#include <iterator>

namespace {
// Retain the native hit area and keyboard behavior. Choose contrasting
// colors for the mark even when the entire row is selected.
void drawCheck(QPainter *painter, const QRect &indicator, const QColor &ink, const QColor &paper,
               bool checked, bool enabled)
{
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    if (!enabled) painter->setOpacity(0.35);
    painter->setPen(ink);
    painter->setBrush(checked ? ink : paper);
    painter->drawRoundedRect(QRectF(indicator).adjusted(0.5, 0.5, -0.5, -0.5), 2, 2);
    if (checked) {
        painter->save();
        painter->translate(indicator.topLeft());
        painter->scale(indicator.width() / 14.0, indicator.height() / 14.0);
        painter->setPen(QPen(paper, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter->drawPolyline(QPolygonF{{3, 7}, {6, 10}, {11, 4}});
        painter->restore();
    }
    painter->restore();
}

class ConnectionRow final : public QStyledItemDelegate
{
public:
    explicit ConnectionRow(QListWidget *parent, bool showStatus)
        : QStyledItemDelegate(parent), showStatus_(showStatus)
    {
        widget_helpers::PanelStyle::list(parent, widget_helpers::PanelStyle::List::Connections);
    }

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const override
    {
        return {1, option.fontMetrics.height() * (showStatus_ ? 2 : 1) + 18};
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QStyleOptionViewItem row(option);
        initStyleOption(&row, index);
        auto *style = row.widget->style();
        const auto area = style->subElementRect(QStyle::SE_ItemViewItemText, &row, row.widget).adjusted(3, 0, -3, 0);
        const auto indicator = style->subElementRect(QStyle::SE_ItemViewItemCheckIndicator, &row, row.widget);
        row.features.setFlag(QStyleOptionViewItem::HasCheckIndicator, false);
        const auto name = row.text;
        row.text.clear();
        style->drawControl(QStyle::CE_ItemViewItem, &row, painter, row.widget);

        painter->save();
        const bool selected = row.state & QStyle::State_Selected;
        const auto ink = row.palette.color(selected ? QPalette::HighlightedText : QPalette::ButtonText);
        const auto paper = row.palette.color(selected ? QPalette::Highlight : QPalette::Button);
        const bool checked = row.checkState == Qt::Checked;
        drawCheck(painter, indicator, ink, paper, checked, index.flags().testFlag(Qt::ItemIsUserCheckable));
        painter->setPen(ink);
        const int line = row.fontMetrics.height();
        const int mid = area.center().y();
        const auto title = showStatus_ ? QRect(area.left(), mid - line, area.width(), line) : area;
        painter->drawText(title, Qt::AlignVCenter, row.fontMetrics.elidedText(name, Qt::ElideRight, area.width()));
        if (showStatus_) {
            auto state = index.data(Qt::UserRole + 2).toString();
            if (state.isEmpty()) state = checked ? tr("Open") : tr("Closed");
            const auto subtitle = index.data(Qt::UserRole + 1).toString() + " · " + state;
            painter->setOpacity(0.8);
            painter->drawText(QRect(area.left(), mid + 2, area.width(), line), Qt::AlignVCenter,
                              row.fontMetrics.elidedText(subtitle, Qt::ElideRight, area.width()));
        }
        painter->restore();
    }

private:
    const bool showStatus_;
};

// Display order is independent of the underlying QThread priority values.
struct PriorityOption {
    QThread::Priority value;
    const char *label;
};

constexpr PriorityOption priorities[] = {
    {QThread::HighestPriority, "Highest Priority"},
    {QThread::HighPriority, "High Priority"},
    {QThread::IdlePriority, "Idle Priority"},
    {QThread::InheritPriority, "Inherit Priority"},
    {QThread::LowPriority, "Low Priority"},
    {QThread::LowestPriority, "Lowest Priority"},
    {QThread::NormalPriority, "Normal Priority"},
    {QThread::TimeCriticalPriority, "Time Critical Priority"},
};
} // namespace

namespace widget_helpers {
namespace {
// A navigation branch must not steal the active editor's selection. Qt
// otherwise makes a non-selectable item current on mouse press.
class TreeRows final : public QStyledItemDelegate
{
public:
    TreeRows(QTreeWidget *view, bool picker) : QStyledItemDelegate(view), view_(view)
    {
        if (picker) view->viewport()->installEventFilter(this);
    }

    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        // QTreeWidgetItem editability applies to every column, including checkbox cells.
        if (index.data(Qt::CheckStateRole).isValid()) return nullptr;
        return QStyledItemDelegate::createEditor(parent, option, index);
    }

    void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        if (index.column() == 0 && !index.parent().isValid() && view_->isFirstColumnSpanned(index.row(), {})) {
            option->backgroundBrush = option->palette.button();
            option->palette.setBrush(QPalette::Text, option->palette.buttonText());
        }
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        if (!index.data(Qt::CheckStateRole).isValid() || !(option.state & QStyle::State_Selected)) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }
        QStyleOptionViewItem cell(option);
        initStyleOption(&cell, index);
        auto *style = view_->style();
        const auto indicator = style->subElementRect(QStyle::SE_ItemViewItemCheckIndicator, &cell, view_);
        cell.features.setFlag(QStyleOptionViewItem::HasCheckIndicator, false);
        style->drawControl(QStyle::CE_ItemViewItem, &cell, painter, view_);
        drawCheck(painter, indicator, cell.palette.highlightedText().color(), cell.palette.highlight().color(),
                  cell.checkState == Qt::Checked, index.flags().testFlag(Qt::ItemIsUserCheckable));
    }

private:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched != view_->viewport())
            return QStyledItemDelegate::eventFilter(watched, event);
        if (event->type() != QEvent::MouseButtonPress && event->type() != QEvent::MouseButtonDblClick)
            return false;
        auto *mouse = static_cast<QMouseEvent *>(event);
        auto *item = view_->itemAt(mouse->position().toPoint());
        if (mouse->button() != Qt::LeftButton || !item || item->flags().testFlag(Qt::ItemIsSelectable))
            return false;
        if (event->type() == QEvent::MouseButtonPress && item->childCount())
            item->setExpanded(!item->isExpanded());
        return true;
    }

    QTreeWidget *view_;
};

constexpr auto appearanceKey = "kgroundcontrol/appearance";

QPalette darkColors()
{
    QPalette darkPalette(QColor(53, 53, 53));
    darkPalette.setColor(QPalette::BrightText, Qt::red);
    darkPalette.setColor(QPalette::WindowText, Qt::white);
    darkPalette.setColor(QPalette::ToolTipBase, QColor(50, 50, 50));
    darkPalette.setColor(QPalette::ToolTipText, QColor(230, 230, 230));
    darkPalette.setColor(QPalette::Text, Qt::white);
    darkPalette.setColor(QPalette::ButtonText, Qt::white);
    darkPalette.setColor(QPalette::HighlightedText, Qt::black);
    darkPalette.setColor(QPalette::PlaceholderText, QColor(170, 170, 170));
    darkPalette.setColor(QPalette::Disabled, QPalette::Text, QColor(160, 160, 160));
    darkPalette.setColor(QPalette::Disabled, QPalette::WindowText, QColor(160, 160, 160));
    darkPalette.setColor(QPalette::Window, QColor(53, 53, 53));
    darkPalette.setColor(QPalette::Base, QColor(25, 25, 25));
    darkPalette.setColor(QPalette::AlternateBase, QColor(53, 53, 53));
    darkPalette.setColor(QPalette::Button, QColor(53, 53, 53));
    darkPalette.setColor(QPalette::Link, QColor(42, 130, 218));
    darkPalette.setColor(QPalette::Highlight, QColor(42, 130, 218));
    return darkPalette;
}

#ifdef KGC_GNOME_SETTINGS
GSettings *desktopSettings()
{
    if (!qEnvironmentVariable("XDG_CURRENT_DESKTOP").split(':').contains("GNOME", Qt::CaseInsensitive))
        return nullptr;
    auto *source = g_settings_schema_source_get_default();
    if (!source) return nullptr;
    auto *schema = g_settings_schema_source_lookup(source, "org.gnome.desktop.interface", true);
    if (!schema) return nullptr;
    auto *settings = g_settings_schema_has_key(schema, "color-scheme")
                         ? g_settings_new_full(schema, nullptr, nullptr) : nullptr;
    g_settings_schema_unref(schema);
    return settings;
}
#endif

void applyAppearance()
{
    auto choice = QSettings().value(appearanceKey, "system").toString();
#ifdef KGC_GNOME_SETTINGS
    static auto *desktop = desktopSettings();
    if (desktop) {
        static const auto subscription = g_signal_connect(desktop, "changed::color-scheme",
            G_CALLBACK(+[](GSettings *, gchar *, gpointer) {
                QMetaObject::invokeMethod(qApp, applyAppearance, Qt::QueuedConnection);
            }), nullptr);
        Q_UNUSED(subscription);
        if (choice == "system") {
            auto *scheme = g_settings_get_string(desktop, "color-scheme");
            if (qstrcmp(scheme, "prefer-dark") == 0) choice = "dark";
            if (qstrcmp(scheme, "prefer-light") == 0) choice = "light";
            g_free(scheme);
        }
    }
#endif
    if (choice == "dark") qApp->setPalette(darkColors());
    else if (choice == "light") qApp->setPalette(QPalette(QColor(239, 239, 239)));
    else {
        // Clear explicit roles so Qt can resolve them against the platform theme.
        QPalette system;
        system.setResolveMask(0);
        qApp->setPalette(system);
    }
    // Re-polish local style sheets so palette() roles also change in open windows.
    qApp->setStyleSheet("QTextBrowser { background: transparent; }"
                        "QToolTip { background: palette(tool-tip-base); color: palette(tool-tip-text);"
                        " border: 1px solid palette(mid); padding: 4px; }");
}
} // namespace

void PanelStyle::initializeAppearance()
{
    QApplication::setStyle("Fusion");
    applyAppearance();
    // Qt notifies listeners before installing the new desktop palette.
    QObject::connect(qApp->styleHints(), &QStyleHints::colorSchemeChanged, qApp, [] {
        applyAppearance();
    }, Qt::QueuedConnection);
}

void PanelStyle::bindAppearance(QComboBox *selector)
{
    selector->addItem(QObject::tr("System"), "system");
    selector->addItem(QObject::tr("Light"), "light");
    selector->addItem(QObject::tr("Dark"), "dark");
    selector->setCurrentIndex(qMax(0, selector->findData(QSettings().value(appearanceKey))));
    QObject::connect(selector, &QComboBox::currentIndexChanged, selector, [selector] {
        QSettings().setValue(appearanceKey, selector->currentData());
        applyAppearance();
    });
}

void PanelStyle::list(QListWidget *view, List kind)
{
    view->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    view->setMouseTracking(true);
    view->setUniformItemSizes(true);
    if (kind == List::Data) return;
    view->setSpacing(2);
    view->setStyleSheet(QStringLiteral(
        "QListWidget { outline: 0; }"
        "QListWidget::item { padding: %1px 8px; background: palette(button); color: palette(button-text); }"
        "QListWidget::item:hover:!selected { background: palette(midlight); }"
        "QListWidget::item:selected { background: palette(highlight); color: palette(highlighted-text); }")
        .arg(kind == List::Groups ? 11 : 8));
}

void PanelStyle::paintDataRow(QPainter *p, const QStyleOptionViewItem &option)
{
    const auto &palette = option.palette;
    p->setClipRect(option.rect);
    // A light selection tint keeps modified values legible on both themes.
    p->fillRect(option.rect, palette.base());
    if (option.state & QStyle::State_Selected) {
        auto tint = palette.highlight().color();
        tint.setAlpha(45);
        p->fillRect(option.rect, tint);
        p->fillRect(QRect(option.rect.topLeft(), QSize(4, option.rect.height())), palette.highlight());
    } else if (option.state & QStyle::State_MouseOver) {
        p->fillRect(option.rect, palette.alternateBase());
    }
    p->setPen(palette.color(QPalette::Midlight));
    p->drawLine(option.rect.bottomLeft(), option.rect.bottomRight());
}

void PanelStyle::tabs(QTabWidget *pages)
{
    pages->setUsesScrollButtons(true);
    pages->setElideMode(Qt::ElideNone);
    pages->tabBar()->setExpanding(false);
}

void PanelStyle::tabs(QTabBar *bar)
{
    // Standalone bars have no tab pane to cover the native baseline.
    bar->setDrawBase(false);
    bar->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    bar->setExpanding(false);
}

void PanelStyle::tree(QTreeWidget *view, Tree kind)
{
    const bool picker = kind == Tree::Browser || kind == Tree::Inputs;
    view->setSelectionMode(picker ? QAbstractItemView::SingleSelection : QAbstractItemView::NoSelection);
    view->setSelectionBehavior(QAbstractItemView::SelectRows);
    view->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    view->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    view->setExpandsOnDoubleClick(false);
    view->header()->setHighlightSections(false);
    view->setItemDelegate(new TreeRows(view, picker));

    // Paint the selection once, across the item's cells. The branch gutter
    // belongs to the tree structure and stays outside the selection.
    QString css = QStringLiteral("QTreeWidget { outline: 0; show-decoration-selected: 0; }"
                                 "QTreeWidget::branch:selected:!has-children { background: palette(base); }"
                                 "QTreeWidget::item:selected { background: palette(highlight); color: palette(highlighted-text); }");
    if (kind == Tree::Fields || kind == Tree::Browser)
        css += QStringLiteral("QTreeWidget::item { padding: %1px 4px; border-bottom: 1px solid palette(mid); }")
                   .arg(kind == Tree::Fields ? 9 : 6);
    else if (kind == Tree::Inputs)
        css += QStringLiteral("QTreeWidget::item { padding: 0px 6px; }");
    view->setStyleSheet(css);

    QObject::connect(view, &QTreeWidget::itemClicked, view, [](QTreeWidgetItem *item, int column) {
        // Native branch arrows and embedded widgets handle their own clicks.
        if (item->childCount() && !item->data(column, Qt::CheckStateRole).isValid())
            item->setExpanded(!item->isExpanded());
    });
}

namespace {
// No transient parent: a detached panel can sit behind the main window
// or on another monitor without following the main window's stacking order.
class PanelWindow final : public QWidget
{
public:
    explicit PanelWindow(QWidget *view, std::function<void()> onClose)
        : onClose_(std::move(onClose))
    {
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowTitle(view->windowTitle());
        setWindowIcon(view->windowIcon());
        resize(view->size());
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(view);
        view->show();
    }

protected:
    void closeEvent(QCloseEvent *event) override
    {
        if (onClose_) std::exchange(onClose_, {})();
        event->accept();
    }

private:
    std::function<void()> onClose_;
};

class ManagerList final : public QListWidget
{
public:
    using QListWidget::QListWidget;

    QSize minimumSizeHint() const override
    {
        // Keep names readable as the application font changes.
        auto size = QListWidget::minimumSizeHint();
        size.setWidth(sizeHintForColumn(0) + 16);
        return size;
    }
};

class DetachButton final : public QToolButton
{
public:
    explicit DetachButton(QWidget *parent) : QToolButton(parent)
    {
        setObjectName("detachPanel");
        setAccessibleName(tr("Detach panel"));
        setToolTip(tr("Move this panel to a separate window"));
        setAutoRaise(true);
        setFocusPolicy(Qt::StrongFocus);
    }

    QSize sizeHint() const override
    {
        const int side = fontMetrics().height() + 8;
        return {side, side};
    }

    void paintEvent(QPaintEvent *event) override
    {
        QToolButton::paintEvent(event);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.translate(rect().center());
        painter.scale(height() / 30., height() / 30.);
        painter.setPen(QPen(palette().buttonText(), 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        // Two overlapping pages with an outward arrow.
        painter.drawPolyline(QPolygonF{{-5, -4}, {-9, -4}, {-9, 9}, {4, 9}, {4, 5}});
        painter.drawPolyline(QPolygonF{{1, -8}, {-5, -8}, {-5, 5}, {8, 5}, {8, -1}});
        painter.drawLine(1, -2, 9, -10);
        painter.drawPolyline(QPolygonF{{3, -10}, {9, -10}, {9, -4}});
    }
};
} // namespace

PanelWorkspace::PanelWorkspace(QStackedWidget *pages)
    : QSplitter(Qt::Horizontal), navigation_(new ManagerList(this)), pages_(pages)
{
    setObjectName("managerWorkspace");
    setChildrenCollapsible(false);
    navigation_->setObjectName("managerList");
    navigation_->setAccessibleName(tr("Managers"));
    PanelStyle::list(navigation_, PanelStyle::List::Groups);


    // A manager with a wide toolbar must not resize the entire workspace.
    // Scroll only when the active panel has exhausted its own responsive layout.
    auto *viewport = new QScrollArea(this);
    viewport->setFrameShape(QFrame::NoFrame);
    viewport->setWidgetResizable(true);
    viewport->setWidget(pages_);
    connect(pages_, &QStackedWidget::currentChanged, this, [this, viewport] {
        viewport->horizontalScrollBar()->setValue(0);
        viewport->verticalScrollBar()->setValue(0);
    });
    setStretchFactor(1, 1);
    connect(navigation_, &QListWidget::currentRowChanged, this, &PanelWorkspace::select);
}

PanelWorkspace::~PanelWorkspace()
{
    closeViews();
}

void PanelWorkspace::addPage(const QString &title, Policy policy, QWidget *page)
{
    auto *item = new QListWidgetItem(title, navigation_);
    item->setTextAlignment(Qt::AlignCenter);
    item->setToolTip(title);
    entries_.append({policy, {}, page, {}});
}

void PanelWorkspace::addPanel(const QString &title, Policy policy, Factory create)
{
    addPage(title, policy, nullptr);
    entries_.last().create = std::move(create);
}

void PanelWorkspace::start()
{
    setSizes({navigation_->minimumSizeHint().width(), 1160});
    navigation_->setCurrentRow(0);
}

void PanelWorkspace::select(int row)
{
    if (closing_ || row < 0 || navigation_->item(row)->isHidden()) return;
    previous_ = current_;
    current_ = row;
    auto &entry = entries_[row];
    if (!entry.view) {
        entry.view = entry.create();
        pages_->addWidget(entry.view);
    }
    auto *view = entry.view.data();
    const auto title = navigation_->item(row)->text();
    if (view->windowTitle().isEmpty()) view->setWindowTitle(title);
    if (entry.policy != Policy::Attached && !entry.detach) {
        // Share the panel's first row. Tab-first panels have a native corner
        // slot, while source selectors and command bars use a horizontal row.
        auto *first = view->layout()->itemAt(0);
        auto *button = new DetachButton(view);
        if (auto *bar = qobject_cast<QHBoxLayout *>(first->layout()))
            bar->addWidget(button);
        else if (auto *tabs = qobject_cast<QTabWidget *>(first->widget()))
            tabs->setCornerWidget(button);
        else
            view->layout()->addWidget(button);
        connect(button, &QToolButton::clicked, this, &PanelWorkspace::detachCurrent);
        entry.detach = button;
    }
    // QStackedLayout normally takes the largest minimum of all visited pages.
    for (int i = 0; i < pages_->count(); ++i) {
        auto *page = pages_->widget(i);
        const auto policy = page == view ? QSizePolicy::Preferred : QSizePolicy::Ignored;
        page->setSizePolicy(policy, policy);
    }
    pages_->setCurrentWidget(view);
}

void PanelWorkspace::detachCurrent()
{
    const int row = current_;
    if (row < 0 || closing_) return;
    auto &entry = entries_[row];
    if (entry.policy == Policy::Attached) return;
    const bool unique = entry.policy == Policy::Unique;
    auto *view = entry.view.data();
    int next = previous_;
    if (next < 0 || next == row || navigation_->item(next)->isHidden()) {
        next = 0;
        while (next < navigation_->count() && (next == row || navigation_->item(next)->isHidden())) ++next;
        if (next == navigation_->count()) return;
    }
    navigation_->setCurrentRow(next);
    pages_->removeWidget(view);
    view->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    entry.detach->hide();
    if (unique) {
        navigation_->item(row)->setHidden(true);
    } else {
        // QTabWidget still consults its corner widget when painting the frame,
        // even after the button is hidden. Unregister it before deletion.
        auto *tabs = qobject_cast<QTabWidget *>(entry.detach->parentWidget());
        if (tabs && tabs->cornerWidget() == entry.detach)
            tabs->setCornerWidget(nullptr);
        entry.detach->deleteLater();
        entry.detach.clear();
        entry.view.clear();
    }

    const auto key = view->objectName() + "/geometry";
    auto *window = new PanelWindow(view, [this, view, row, unique, key] {
        if (unique) {
            QSettings().setValue(key, view->window()->saveGeometry());
            // Restore the entry without taking focus from the current task.
            view->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
            pages_->addWidget(view);
            entries_[row].detach->show();
            navigation_->item(row)->setHidden(false);
        } else {
            view->close();
        }
    });
    if (unique) window->restoreGeometry(QSettings().value(key).toByteArray());
    windows_.insert(window);
    connect(window, &QObject::destroyed, this, [this, window] { windows_.remove(window); });
    window->show();
}

void PanelWorkspace::closeViews()
{
    if (closing_) return;
    closing_ = true;
    // Complete deferred window deletions while the shared services still exist.
    const auto windows = windows_;
    for (auto *window : windows) {
        window->close();
        delete window;
    }
    for (auto &entry : entries_) {
        if (!entry.create || !entry.view) continue;
        entry.view->close();
        delete entry.view.data();
    }
}

namespace Priority {
const QStringList keys = [] {
    QStringList labels;
    for (const auto &option : priorities) labels.append(QString::fromLatin1(option.label));
    return labels;
}();

bool key2value(const QString &key, QThread::Priority &value)
{
    const auto row = keys.indexOf(key);
    if (row < 0) return false;
    value = priorities[row].value;
    return true;
}

QString value2key(QThread::Priority value)
{
    for (const auto &option : priorities)
        if (option.value == value) return QString::fromLatin1(option.label);
    return {};
}

int index(QThread::Priority value)
{
    for (int i = 0; i < std::ssize(priorities); ++i)
        if (priorities[i].value == value) return i;
    return 0;
}
} // namespace Priority

void installConnectionRows(QListWidget *list, bool showStatus)
{
    list->setItemDelegate(new ConnectionRow(list, showStatus));
}

void setCommandButtonActive(QPushButton *button, bool active)
{
    if (!button->property("telemetryStyleInitialized").toBool()) {
        button->setMinimumHeight(button->sizeHint().height());
        button->setProperty("telemetryStyleInitialized", true);
    }
    const QString color = button->window()->palette().color(QPalette::Window).lightness() > 128
        ? QStringLiteral("#a93232") : QStringLiteral("#e17878");
    const QString style = QStringLiteral("QPushButton[telemetryActive=\"true\"] { border: 2px solid %1; border-radius: 4px; font-weight: 600; background-color: palette(button); color: palette(button-text); }").arg(color);
    if (button->styleSheet() != style) button->setStyleSheet(style);
    if (button->property("telemetryActive").isValid() && button->property("telemetryActive").toBool() == active) return;
    button->setProperty("telemetryActive", active);
    button->style()->unpolish(button);
    button->style()->polish(button);
    button->update();
}

} // namespace widget_helpers
