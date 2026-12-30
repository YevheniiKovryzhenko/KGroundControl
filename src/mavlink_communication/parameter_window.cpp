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

#include "general/widget_helpers.h"
#include "mavlink_communication/parameter_window.h"
#include "hardware_io/connection_manager.h"

#include <QComboBox>
#include <QDoubleValidator>
#include <cmath>
#include <limits>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QCheckBox>
#include <QFormLayout>
#include <QProgressBar>
#include <QStyledItemDelegate>
#include <QPainter>
#include <QTabWidget>
#include <QSplitter>
#include <QVBoxLayout>
#include <algorithm>

namespace
{
QString groupName(const QString &name, const QJsonObject &metadata)
{
    const auto group = metadata["group"].toString();
    if (!group.isEmpty())
        return group;
    const auto prefix = name.section('_', 0, 0);
    return prefix.isEmpty() || prefix == name ? QObject::tr("Other") : prefix;
}

QString typeName(int type)
{
    static const QStringList names{"Unknown", "UInt8",  "Int8",  "UInt16", "Int16", "UInt32",
                                   "Int32",   "UInt64", "Int64", "Float",  "Double"};
    return names.value(type, names.first());
}

QLabel *label(QWidget *parent)
{
    auto *result = new QLabel(parent);
    result->setTextFormat(Qt::PlainText);
    result->setWordWrap(true);
    result->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return result;
}

enum ItemRole
{
    NameRole = Qt::UserRole,
    ValueRole,
    SummaryRole,
    ModifiedRole
};

// Firmware defaults are JSON doubles. Compare in the vehicle's precision so
// a float such as 4.05 is not flagged because its binary representation differs.
bool isModified(const ParameterValue &value, const QJsonObject &meta)
{
    const auto def = meta["default"];
    if (!def.isDouble() || value.text.isEmpty())
        return false;
    if (value.type == MAV_PARAM_TYPE_REAL32)
        return value.wire != float(def.toDouble());
    return value.text.toDouble() != def.toDouble();
}

QString enumLabel(const QString &number, const QString &description)
{
    return description.trimmed().isEmpty() ? number : description;
}

QString formattedValue(const QString &number, const QJsonObject &meta)
{
    if (number.isEmpty())
        return QStringLiteral("—");
    const auto choices = meta["values"].toArray();
    for (const auto &item : choices) {
        const auto choice = item.toObject();
        if (choice["value"].toVariant().toString() == number && !choice["description"].toString().isEmpty())
            return enumLabel(number, choice["description"].toString());
    }
    return (number + " " + meta["units"].toString()).trimmed();
}

// Paint a single selectable row. At narrow widths move the description below
// the name and value, keeping both readable without horizontal scrolling.
class ParameterRow : public QStyledItemDelegate
{
public:
    explicit ParameterRow(QListWidget *list) : QStyledItemDelegate(list), list_(list) {}
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const override
    {
        const int lines = compact(option.fontMetrics) ? 2 : 1;
        return {1, lines * option.fontMetrics.height() + 18};
    }

    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const bool selected = option.state & QStyle::State_Selected;
        const auto &palette = option.palette;
        const auto &fm = option.fontMetrics;
        const int width = option.rect.width() - 20;
        const bool stacked = compact(fm);
        const int nameWidth =
            qMin(fm.horizontalAdvance("MMMMMMMMMMMMMMMM") + 8, width * (stacked ? 59 : 34) / 100);
        const int valueWidth = stacked ? width - nameWidth : width / 4;
        p->save();
        widget_helpers::PanelStyle::paintDataRow(p, option);
        p->translate(option.rect.left() + 10, option.rect.top() + 8);
        p->setFont(option.font);
        auto draw = [&](int x, int y, int w, int role) {
            p->drawText(QRect(x, y, w, fm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                        fm.elidedText(index.data(role).toString(), Qt::ElideRight, qMax(0, w - 5)));
        };
        p->setPen(palette.color(QPalette::Text));
        draw(0, 0, nameWidth, NameRole);
        if (index.data(ModifiedRole).toBool()) {
            const auto background = palette.color(QPalette::Base);
            p->setPen(background.lightness() < 140 ? QColor("#ff6969") : QColor("#b51f32"));
        }
        draw(nameWidth, 0, valueWidth, ValueRole);
        p->setPen(palette.color(QPalette::Text));
        if (!selected)
            p->setOpacity(0.78);
        const int x = stacked ? 0 : nameWidth + valueWidth;
        draw(x, stacked ? fm.height() + 2 : 0, width - x, SummaryRole);
        p->restore();
    }

private:
    bool compact(const QFontMetrics &fm) const { return list_->viewport()->width() < 72 * fm.averageCharWidth(); }
    QListWidget *list_;
};

} // namespace

// Reject out-of-range keystrokes and pastes. A prefix such as "1" when the
// minimum is 10 can still grow into a valid number, but cannot be written.
class ParameterWindow::Validator : public QDoubleValidator
{
public:
    explicit Validator(QObject *parent) : QDoubleValidator(parent)
    {
        auto locale = QLocale::c();
        locale.setNumberOptions(QLocale::RejectGroupSeparator);
        setLocale(locale);
    }

    void configure(const ParameterValue &value, const QJsonObject &meta, bool allow)
    {
        original = value.text;
        const bool real = value.type == MAV_PARAM_TYPE_REAL32;
        double minimum = -std::numeric_limits<float>::max();
        double maximum = std::numeric_limits<float>::max();
        if (value.type >= MAV_PARAM_TYPE_UINT8 && value.type <= MAV_PARAM_TYPE_INT32) {
            const bool isSigned = value.type % 2 == 0;
            const int bits = 8 << ((value.type - 1) / 2);
            const auto limit = qint64(1) << (bits - int(isSigned));
            minimum = isSigned ? -limit : 0;
            maximum = limit - 1;
        }
        if (!allow) {
            minimum = qMax(minimum, meta["min"].toDouble(minimum));
            maximum = qMin(maximum, meta["max"].toDouble(maximum));
        }
        setNotation(real ? ScientificNotation : StandardNotation);
        setRange(minimum, maximum, real ? -1 : 0);
    }

    State validate(QString &text, int &position) const override
    {
        const auto state = QDoubleValidator::validate(text, position);
        if (state == Invalid) return Invalid;
        bool ok = false;
        const double value = text.toDouble(&ok);
        if (!ok) return state;
        if (!std::isfinite(value)) return Invalid;
        if (value >= bottom() && value <= top()) return Acceptable;
        // Allow unfinished prefixes such as "1" for 10..20 and "0." for
        // 0.5..2, but reject digits that cannot lead to an allowed value.
        if ((value >= 0 && value < bottom()) || (value <= 0 && value > top())) {
            const double low = value < bottom() ? bottom() : -top();
            const double high = value < bottom() ? top() : -bottom();
            const int dot = text.indexOf('.');
            if (dot >= 0) {
                const double step = std::pow(10.0, dot + 1 - text.size());
                return std::abs(value) + step > low ? Intermediate : Invalid;
            }
            if (!value || (decimals() != 0 && std::abs(value) + 1 > low))
                return Intermediate;
            for (double scale = 10; std::abs(value) * scale <= high; scale *= 10) {
                if ((std::abs(value) + 1) * scale > low)
                    return Intermediate;
            }
        }
        return Invalid;
    }

    void fixup(QString &text) const override { text = original; }
    QString original;
};

namespace {
class ParameterList : public QListWidget
{
public:
    using QListWidget::QListWidget;
    void resizeEvent(QResizeEvent *event) override
    {
        QListWidget::resizeEvent(event);
        scheduleDelayedItemsLayout();
    }
};

QLabel *addFact(QFormLayout *form, const QString &name, const QString &value, bool alignRight = false)
{
    if (value.isEmpty())
        return nullptr;
    auto *field = label(form->parentWidget());
    field->setText(value);
    if (alignRight) field->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->addRow(name, field);
    return field;
}
} // namespace

ParameterWindow::ParameterWindow(connection_manager *ports, mavlink_manager *manager, QWidget *parent)
    : QWidget(parent), ports_(ports), manager_(manager)
{
    setWindowTitle(tr("Parameters"));
    resize(1180, 680);
    auto *layout = new QVBoxLayout(this);
    auto *toolbar = new QHBoxLayout;
    layout->addLayout(toolbar);
    toolbar->addWidget(new QLabel(tr("Port")));
    port_ = new QComboBox;
    port_->setMinimumWidth(150);
    port_->setPlaceholderText(tr("Select an active port"));
    port_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    port_->setMinimumContentsLength(15);
    toolbar->addWidget(port_);
    toolbar->addWidget(new QLabel(tr("System ID")));
    system_ = new QComboBox;
    system_->setMinimumContentsLength(4);
    system_->setPlaceholderText(tr("None"));
    toolbar->addWidget(system_);
    fetch_ = new QPushButton(tr("Fetch"));
    toolbar->addWidget(fetch_);
    auto *gap = new QHBoxLayout;
    gap->setContentsMargins(8, 0, 8, 0);
    toolbar->addLayout(gap, 1);
    progress_ = new QProgressBar;
    progress_->setAlignment(Qt::AlignCenter);
    progress_->setStyleSheet(
        "QProgressBar { border: 1px solid palette(mid); border-radius: 3px; text-align: center; }"
        "QProgressBar::chunk { background-color: #2485cf; }");
    gap->addWidget(progress_);
    status_ = label(this);
    status_->setWordWrap(false);
    status_->setAlignment(Qt::AlignCenter);
    status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    gap->addWidget(status_);
    auto *clear = new QPushButton(tr("Clear all"));
    clear->setToolTip(tr("Discard cached parameters for every system. Vehicle settings are unchanged."));
    toolbar->addWidget(clear);
    search_ = new QLineEdit;
    search_->setPlaceholderText(tr("Search this group by name or description"));
    search_->setClearButtonEnabled(true);
    auto *filters = new QHBoxLayout;
    filters->addWidget(search_, 1);
    modified_ = new QCheckBox(tr("Show modified only"));
    modified_->setToolTip(tr("Show values that differ from a known firmware default."));
    filters->addWidget(modified_);

    connect(modified_, &QCheckBox::toggled, this, &ParameterWindow::populateNames);

    auto *splitter = new QSplitter;
    splitter->setChildrenCollapsible(false);
    layout->addWidget(splitter, 1);
    groups_ = new QListWidget(splitter);
    widget_helpers::PanelStyle::list(groups_, widget_helpers::PanelStyle::List::Groups);
    auto *browser = new QWidget(splitter);
    auto *browserLayout = new QVBoxLayout(browser);
    browserLayout->setContentsMargins(0, 0, 0, 0);
    browserLayout->addLayout(filters);
    names_ = new ParameterList(browser);
    browserLayout->addWidget(names_, 1);
    names_->setItemDelegate(new ParameterRow(names_));
    widget_helpers::PanelStyle::list(names_, widget_helpers::PanelStyle::List::Data);
    auto *scroll = new QScrollArea(splitter);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    tabs_ = new QTabWidget;
    widget_helpers::PanelStyle::tabs(tabs_);
    scroll->setWidget(tabs_);
    auto *page = new QWidget;
    tabs_->addTab(page, tr("Editor"));
    auto *form = new QVBoxLayout(page);
    form->setSpacing(10);
    summary_ = label(page);
    form->addWidget(summary_);
    auto *entry = new QHBoxLayout;
    valueLabel_ = new QLabel(tr("Value"));
    entry->addWidget(valueLabel_);
    editor_ = new QLineEdit;
    validator_ = new Validator(editor_);
    editor_->setValidator(validator_);
    choices_ = new QComboBox;
    choices_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    entry->addWidget(editor_, 1);
    entry->addWidget(choices_, 1);
    units_ = label(page);
    entry->addWidget(units_);
    form->addLayout(entry);
    auto *draftButtons = new QHBoxLayout;
    revert_ = new QPushButton(tr("Revert"));
    reset_ = new QPushButton(tr("Reset to default"));
    reset_->setToolTip(tr("Load the firmware default into the editor. Click Write to send it."));
    draftButtons->addWidget(revert_);
    draftButtons->addWidget(reset_);
    form->addLayout(draftButtons);
    auto *actions = new QHBoxLayout;
    read_ = new QPushButton(tr("Read"));
    read_->setToolTip(tr("Replace the draft with this parameter from the selected port."));
    write_ = new QPushButton(tr("Write"));
    write_->setToolTip(tr("Send this value to the selected system on the selected port."));
    actions->addWidget(read_);
    actions->addWidget(write_);
    form->addLayout(actions);
    limits_ = new QFormLayout;
    limits_->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->addLayout(limits_);
    hint_ = label(page);
    form->addWidget(hint_);
    description_ = label(page);
    form->addWidget(description_);
    form->addStretch();
    override_ = new QCheckBox(tr("Allow values outside limits"));
    form->addWidget(override_);
    auto *details = new QWidget;
    tabs_->addTab(details, tr("Details"));
    details_ = new QFormLayout(details);
    details_->setVerticalSpacing(10);
    splitter->setSizes({220, 540, 400});
    connect(reset_, &QPushButton::clicked, this,
            [this] { setDraft(data_.metadata.value(currentName_)["default"].toVariant().toString()); });
    connect(revert_, &QPushButton::clicked, this, &ParameterWindow::showDetails);
    connect(editor_, &QLineEdit::textChanged, this, &ParameterWindow::updateActions);
    connect(choices_, &QComboBox::currentIndexChanged, this, &ParameterWindow::updateActions);
    connect(override_, &QCheckBox::toggled, this, [this](bool allow) {
        const auto text = draftValue();
        const bool useChoices = choices_->count() && !allow;
        choices_->setVisible(useChoices);
        editor_->setVisible(!useChoices);
        const auto meta = data_.metadata.value(currentName_);
        validator_->configure(data_.values.value(currentName_), meta, allow);
        if (defaultValue_ && choices_->count()) {
            const auto number = meta["default"].toVariant().toString();
            defaultValue_->setText(allow ? number : formattedValue(number, meta));
        }
        const bool listed = !useChoices || choices_->findData(text) >= 0;
        const bool valid = listed && editor_->hasAcceptableInput() && !outsideParameterRange(meta, text.toDouble());
        setDraft(allow || valid ? text : original_);
        if (allow) {
            editor_->setFocus();
            editor_->selectAll();
        }
    });

    auto *store = manager->report_store()->parameters();
    connect(this, &ParameterWindow::query, store, &ParameterStore::query);
    connect(this, &ParameterWindow::fetch, store, &ParameterStore::fetch);
    connect(this, &ParameterWindow::read, store, &ParameterStore::read);
    connect(this, &ParameterWindow::edit, store, &ParameterStore::edit);
    connect(this, &ParameterWindow::clearAll, store, &ParameterStore::clear);
    connect(store, &ParameterStore::snapshot, this, &ParameterWindow::showSnapshot);
    connect(store, &ParameterStore::systemsChanged, this, [this](const QList<int> &ids) {
        if (ids == cached_)
            return;
        cached_ = ids;
        refreshSystems();
    });
    connect(store, &ParameterStore::cleared, this, [this] {
        data_ = {};
        populateGroups();
        updateActions();
    });
    connect(ports, &connection_manager::port_names_updated, this, &ParameterWindow::refreshPorts);
    connect(manager, &mavlink_manager::source_endpoints_changed, this, &ParameterWindow::refreshSystems);
    connect(manager, &mavlink_manager::sysid_list_changed, this, &ParameterWindow::refreshSystems);
    connect(system_, &QComboBox::currentIndexChanged, this, &ParameterWindow::selectSystem);
    connect(port_, &QComboBox::activated, this, [this] {
        selectedPort_ = port_->currentData().toULongLong();
        restoreRoute_ = false;
        updateActions();
    });
    connect(fetch_, &QPushButton::clicked, this, [this] {
        fetch_->setEnabled(false);
        emit fetch(systemId(), route());
    });
    connect(clear, &QPushButton::clicked, this, &ParameterWindow::clearAll);
    connect(groups_, &QListWidget::currentRowChanged, this, &ParameterWindow::populateNames);
    connect(search_, &QLineEdit::textChanged, this, &ParameterWindow::populateNames);
    connect(names_, &QListWidget::currentRowChanged, this, &ParameterWindow::showDetails);
    // Editing only changes the draft. Sending requires the explicit Write action.
    connect(read_, &QPushButton::clicked, this, [this] { submit(false); });
    connect(write_, &QPushButton::clicked, this, [this] { submit(true); });
    refreshPorts();
    if (!systemId())
        selectSystem();
}

ParameterRoute ParameterWindow::route() const
{
    Generic_Port *device = nullptr;
    const auto id = port_->currentData().toULongLong();
    if (!ports_->get_port_by_id(id, &device) || !device->property("active").toBool())
        return {};
    return {id, device->property("generation").toULongLong()};
}

void ParameterWindow::refreshPorts()
{
    const QSignalBlocker blocker(port_);
    port_->clear();
    for (const auto &name : ports_->get_names())
        if (ports_->is_enabled(name))
            port_->addItem(name, ports_->port_id(name));
    selectPort(selectedPort_);
    refreshSystems();
    updateActions();
}

void ParameterWindow::selectPort(quint64 id)
{
    selectedPort_ = id;
    const int index = id ? port_->findData(id) : -1;
    port_->setPlaceholderText(id ? tr("Port unavailable") : tr("Select an active port"));
    port_->setCurrentIndex(index);
}

void ParameterWindow::refreshSystems()
{
    const auto previous = systemId();
    auto ids = cached_;
    for (const auto id : manager_->get_sysids()) {
        if (!id || ids.contains(id))
            continue;
        for (const auto &name : ports_->get_names()) {
            if (manager_->source_has_endpoint(
                    ports_->port_id(name), id,
                    static_cast<mavlink_enums::mavlink_component_id>(MAV_COMP_ID_AUTOPILOT1))) {
                ids.append(id);
                break;
            }
        }
    }
    std::sort(ids.begin(), ids.end());
    const auto latest = manager_->latest_target(0, MAV_COMP_ID_AUTOPILOT1);
    int wanted = selectedSystem_;
    if (!wanted && !ids.isEmpty()) wanted = ids.contains(latest.system) ? latest.system : ids.first();
    {
        const QSignalBlocker blocker(system_);
        system_->clear();
        for (int id : ids)
            system_->addItem(QString::number(id), id);
        system_->setPlaceholderText(selectedSystem_ ? tr("%1 offline").arg(selectedSystem_) : tr("None"));
        system_->setCurrentIndex(ids.indexOf(wanted));
    }
    if (previous != systemId()) selectSystem();
    else if (!selectedPort_ && port_->count()) {
        const auto source = manager_->latest_target(systemId(), MAV_COMP_ID_AUTOPILOT1).source;
        selectPort(source ? source : port_->itemData(0).toULongLong());
        updateActions();
    }
}

quint8 ParameterWindow::systemId() const
{
    return system_->currentData().toUInt();
}

void ParameterWindow::selectSystem()
{
    if (systemId()) {
        const auto previousSystem = selectedSystem_;
        selectedSystem_ = systemId();
        const auto source = manager_->latest_target(systemId(), MAV_COMP_ID_AUTOPILOT1).source;
        // A port chosen before the first heartbeat is an explicit selection.
        if (previousSystem && previousSystem != selectedSystem_)
            restoreRoute_ = true;
        if (source && (!selectedPort_ || (restoreRoute_ && selectedSystem_ != previousSystem)))
            selectPort(source);
        else if (!selectedPort_ && port_->count())
            selectPort(port_->itemData(0).toULongLong());
    }
    data_ = {};
    search_->clear();
    modified_->setChecked(false);
    populateGroups();
    updateActions();
    emit query(systemId());
}

void ParameterWindow::showSnapshot(quint8 system, const ParameterSnapshot &data)
{
    if (system != systemId())
        return;
    if (restoreRoute_ && system) {
        if (data.lastRoute.port)
            selectPort(data.lastRoute.port);
        restoreRoute_ = false;
    }
    bool membershipChanged = false;
    if (modified_->isChecked() && !data.fetching) {
        for (auto it = data.values.cbegin(); it != data.values.cend(); ++it) {
            const auto meta = data.metadata.value(it.key());
            if (isModified(*it, meta) != isModified(data_.values.value(it.key()), meta)) {
                membershipChanged = true;
                break;
            }
        }
    }
    const bool rebuild = membershipChanged || data.fetching != data_.fetching ||
                         data.metadata.size() != data_.metadata.size() ||
                         data.values.size() != data_.values.size();
    const auto draftName = currentName_;
    const auto draft = draftValue();
    const bool editing = hasDraft() && (data_.pending != currentName_ || !data.pending.isEmpty() ||
                                        data.values.value(currentName_).text == original_);
    const bool manual = override_->isChecked();
    const auto previous = original_;
    data_ = data;
    updateActions();
    if (data.fetching) {
        if (groups_->count())
            populateGroups();
        return;
    }
    if (rebuild) {
        populateGroups();
        // Metadata may arrive after a user starts typing into a prefix group.
        if (editing && draftName == currentName_ && previous == original_) {
            if (manual && !override_->isHidden())
                override_->setChecked(true);
            if (choices_->isHidden() || choices_->findData(draft) >= 0)
                setDraft(draft);
        }
    } else {
        // Refresh visible values in place to preserve scroll and unfinished edits.
        for (int row = 0; row < names_->count(); ++row) {
            auto *item = names_->item(row);
            const auto name = item->data(Qt::UserRole).toString();
            const auto meta = data_.metadata.value(name);
            const auto value = data_.values.value(name);
            const auto text = formattedValue(value.text, meta);
            item->setData(ModifiedRole, isModified(value, meta));
            if (item->data(ValueRole).toString() != text) {
                item->setData(ValueRole, text);
                item->setToolTip(name + "    " + text + "\n" + item->data(SummaryRole).toString());
            }
        }
        if (!editing && (!override_->isChecked() || original_ != data_.values.value(currentName_).text))
            showDetails();
        else if (original_ != data_.values.value(currentName_).text) {
            hint_->setText(tr("Vehicle value changed. Read it again before writing."));
            hint_->show();
        }
    }
}

void ParameterWindow::updateActions()
{
    const bool busy = data_.fetching || !data_.pending.isEmpty();
    modified_->setEnabled(!data_.metadata.isEmpty() || modified_->isChecked());
    const bool online = systemId() && route().port;
    fetch_->setEnabled(online && !busy);
    progress_->setVisible(data_.fetching);
    status_->setVisible(!data_.fetching);
    if (data_.fetching) {
        progress_->setRange(0, qMax(1, data_.expected));
        progress_->setValue(data_.received);
        progress_->setFormat(data_.expected ? tr("%1 / %2 parameters").arg(data_.received).arg(data_.expected)
                                            : tr("0 / … parameters"));
    } else {
        progress_->reset();
        status_->setText(data_.status);
    }
    const auto meta = data_.metadata.value(currentName_);
    const bool editable = !busy && !original_.isEmpty() && !meta["readOnly"].toBool();
    const auto draft = draftValue();
    bool ok = false;
    const double number = draft.toDouble(&ok);
    const bool changed = hasDraft();
    const bool outside = ok && outsideParameterRange(meta, number);
    const auto marked = tr("Value *");
    valueLabel_->setMinimumWidth(valueLabel_->fontMetrics().horizontalAdvance(marked));
    valueLabel_->setText(changed ? marked : tr("Value"));
    override_->setEnabled(editable);
    read_->setEnabled(online && !busy && !currentName_.isEmpty());
    write_->setEnabled(online && editable && ok && (editor_->isHidden() || editor_->hasAcceptableInput()) && (!outside || override_->isChecked()) &&
                       original_ == data_.values.value(currentName_).text);
    editor_->setEnabled(editable);
    choices_->setEnabled(editable);
    revert_->setEnabled(!busy && changed);
    reset_->setEnabled(editable && meta.contains("default") &&
        (override_->isChecked() || !outsideParameterRange(meta, meta["default"].toDouble())));
}

QString ParameterWindow::draftValue() const
{
    return choices_->isHidden() ? editor_->text().trimmed() : choices_->currentData().toString();
}

bool ParameterWindow::hasDraft() const
{
    if (currentName_.isEmpty() || original_.isEmpty())
        return false;
    const auto draft = draftValue();
    if (draft == original_)
        return false;
    bool ok = false;
    const auto number = draft.toDouble(&ok);
    if (!ok)
        return true;
    const auto value = data_.values.value(currentName_);
    return value.type == MAV_PARAM_TYPE_REAL32 ? float(number) != original_.toFloat()
                                               : number != original_.toDouble();
}

void ParameterWindow::setDraft(const QString &text)
{
    if (choices_->isHidden())
        editor_->setText(text);
    else
        choices_->setCurrentIndex(choices_->findData(text));
    updateActions();
}

void ParameterWindow::populateGroups()
{
    const QSignalBlocker blocker(groups_);
    const QString selected = groups_->currentItem() ? groups_->currentItem()->text() : QString();
    groups_->clear();
    if (!data_.fetching && !data_.values.isEmpty()) {
        QSet<QString> groups;
        for (auto it = data_.values.cbegin(); it != data_.values.cend(); ++it)
            groups.insert(groupName(it.key(), data_.metadata.value(it.key())));
        auto sorted = groups.values();
        std::sort(sorted.begin(), sorted.end());
        sorted.append(tr("All parameters"));
        for (const auto &group : sorted) {
            auto *item = new QListWidgetItem(group, groups_);
            item->setTextAlignment(Qt::AlignCenter);
            item->setToolTip(group);
        }
        // A firmware group can replace the temporary prefix group while the
        // field is selected. Keep that field visible as the hierarchy changes.
        int row = sorted.indexOf(selected);
        if (row < 0 && !currentName_.isEmpty() && data_.values.contains(currentName_))
            row = sorted.indexOf(groupName(currentName_, data_.metadata.value(currentName_)));
        groups_->setCurrentRow(row < 0 ? sorted.size() - 1 : row);
    }
    populateNames();
}

void ParameterWindow::populateNames()
{
    const QSignalBlocker blocker(names_);
    const auto selected = currentName_;
    const auto filter = search_->text().trimmed();
    names_->clear();
    if (groups_->currentItem()) {
        const auto group = groups_->currentItem()->text();
        const bool all = groups_->currentRow() == groups_->count() - 1;
        for (auto it = data_.values.cbegin(); it != data_.values.cend(); ++it) {
            const auto meta = data_.metadata.value(it.key());
            if (!all && groupName(it.key(), meta) != group)
                continue;
            const bool modified = isModified(*it, meta);
            if (modified_->isChecked() && !modified)
                continue;
            if (!filter.isEmpty() && !it.key().contains(filter, Qt::CaseInsensitive) &&
                !meta["shortDesc"].toString().contains(filter, Qt::CaseInsensitive) &&
                !meta["longDesc"].toString().contains(filter, Qt::CaseInsensitive))
                continue;
            auto *item = new QListWidgetItem(it.key(), names_);
            const auto text = formattedValue(it->text, meta);
            const auto summary = meta["shortDesc"].toString();
            item->setData(NameRole, it.key());
            item->setData(ValueRole, text);
            item->setData(SummaryRole, summary);
            item->setData(ModifiedRole, modified);
            item->setToolTip((it.key() + "    " + text + "\n" + summary).toHtmlEscaped());
            if (it.key() == selected)
                names_->setCurrentItem(item);
        }
    }
    if (!names_->currentItem() && names_->count())
        names_->setCurrentRow(0);
    showDetails();
}

void ParameterWindow::showDetails()
{
    currentName_ = names_->currentItem() ? names_->currentItem()->data(Qt::UserRole).toString() : QString();
    const auto value = data_.values.value(currentName_);
    const auto meta = data_.metadata.value(currentName_);
    original_ = value.text;
    tabs_->setVisible(!currentName_.isEmpty());
    const QSignalBlocker overrideBlocker(override_);
    override_->setChecked(false);
    defaultValue_ = nullptr;
    while (limits_->rowCount())
        limits_->removeRow(0);
    while (details_->rowCount())
        details_->removeRow(0);
    if (currentName_.isEmpty()) {
        editor_->clear();
        choices_->clear();
        updateActions();
        return;
    }
    const auto values = meta["values"].toArray();
    {
        const QSignalBlocker blocker(choices_);
        choices_->clear();
        for (const auto &choice : values) {
            const auto entry = choice.toObject();
            const auto number = entry["value"].toVariant().toString();
            choices_->addItem(enumLabel(number, entry["description"].toString()), number);
        }
        if (!values.isEmpty() && choices_->findData(original_) < 0)
            choices_->addItem(original_, original_);
    }
    override_->setVisible(!values.isEmpty() || meta.contains("min") || meta.contains("max"));
    override_->setText(values.isEmpty() ? tr("Allow values outside limits") : tr("Allow values outside the list or limits"));
    override_->setToolTip(values.isEmpty()
                              ? tr("Allow numeric values outside the firmware minimum and maximum.")
                              : tr("Enter a number manually, including unlisted values and values outside the firmware range."));
    validator_->configure(value, meta, false);
    choices_->setVisible(!values.isEmpty());
    editor_->setVisible(values.isEmpty());
    setDraft(original_);
    const auto units = meta["units"].toString();
    units_->setText(units);
    units_->setVisible(!units.isEmpty());
    summary_->setText(meta["shortDesc"].toString());
    summary_->setVisible(!summary_->text().isEmpty());
    description_->setText(meta["longDesc"].toString().simplified());
    description_->setVisible(!description_->text().isEmpty());
    auto numeric = [&](const QString &key) {
        if (!meta.contains(key))
            return QString();
        return (meta[key].toVariant().toString() + " " + units).trimmed();
    };
    addFact(details_, tr("Parameter"), currentName_);
    addFact(details_, tr("Value"), formattedValue(original_, meta));
    addFact(details_, tr("Group"), groupName(currentName_, meta));
    addFact(details_, tr("Category"), meta["category"].toString());
    addFact(details_, tr("Type"), typeName(value.type));
    addFact(details_, tr("Units"), units);
    for (auto *form : {limits_, details_}) {
        addFact(form, tr("Minimum"), numeric("min"), form == limits_);
        addFact(form, tr("Maximum"), numeric("max"), form == limits_);
        if (meta.contains("default")) {
            const auto text = formattedValue(meta["default"].toVariant().toString(), meta);
            auto *field = addFact(form, tr("Default"), text, form == limits_);
            if (form == limits_)
                defaultValue_ = field;
        }
        const bool reboot = meta["rebootRequired"].toBool();
        auto *required = addFact(form, tr("Reboot required"), reboot ? tr("Yes") : tr("No"), form == limits_);
        if (reboot)
            required->setStyleSheet("color: #e53935;");
    }
    addFact(details_, tr("Increment"), numeric("increment"));
    addFact(details_, tr("Description"), summary_->text());
    addFact(details_, tr("Notes"), description_->text());
    hint_->setText(original_.isEmpty()         ? tr("Waiting for encoding or unsupported type.")
                   : meta["readOnly"].toBool() ? tr("Read only")
                                               : QString());
    hint_->setVisible(!hint_->text().isEmpty());
    updateActions();
}

void ParameterWindow::submit(bool write)
{
    const auto link = route();
    if (!link.port || currentName_.isEmpty())
        return;
    if (write && !write_->isEnabled()) return;
    if (!write) showDetails();
    const auto text = draftValue();
    const bool overrideRange = override_->isChecked();
    override_->setEnabled(false);
    editor_->setEnabled(false);
    choices_->setEnabled(false);
    read_->setEnabled(false);
    write_->setEnabled(false);
    if (write) {
        emit edit(systemId(), link, currentName_, original_, text, overrideRange);
    } else {
        emit read(systemId(), link, currentName_);
    }
}
