#include "ui/sidebar.h"

#include "core/chatsession.h"
#include "core/sessiongrouper.h"
#include "ui/theme.h"
#include "ui_sidebar.h"

#include <QApplication>
#include <QDropEvent>
#include <QHash>
#include <QHeaderView>
#include <QIcon>
#include <QIconEngine>
#include <QKeySequence>
#include <QLineEdit>
#include <QMap>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QShortcut>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
#include <QTextDocument>
#include <QTimer>
#include <QTreeWidget>

#include <algorithm>
#include <functional>

namespace okapi {

namespace {

constexpr auto kSessionIdRole = Qt::UserRole;
constexpr auto kIsGroupRole = Qt::UserRole + 1;
constexpr auto kSectionRole = Qt::UserRole + 2; // "pinned" / "date" / "topics" / "deleted" / "time"
constexpr auto kPinnedRole = Qt::UserRole + 3;
constexpr auto kTopicIdRole = Qt::UserRole + 4; // topic items and chats carry their topic id
constexpr auto kTitleRole = Qt::UserRole + 5;   // plain (un-highlighted) chat title

// The section ("pinned"/"date"/"topics"/"deleted") the item belongs to,
// found by walking up the parents; empty for the "time" sub-groups of
// "Date".
QString sectionOf(const QTreeWidgetItem *item) {
    for (const QTreeWidgetItem *p = item; p; p = p->parent()) {
        const QString section = p->data(0, kSectionRole).toString();
        // The "time" sub-groups belong to the "Date" section.
        if (!section.isEmpty() && section != QLatin1String("time"))
            return section;
    }
    return {};
}

// Vector icon: paints its callback at whatever pixel size Qt requests, so
// the badge stays sharp on high-DPI screens (Qt asks the engine for
// size * devicePixelRatio) instead of upscaling a fixed low-resolution
// bitmap.
class VectorIconEngine : public QIconEngine {
public:
    using Painter = std::function<void(QPainter &, const QRectF &)>;
    explicit VectorIconEngine(Painter painter) : m_painter(std::move(painter)) {}
    [[nodiscard]] QIconEngine *clone() const override { return new VectorIconEngine(*this); }
    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode,
               QIcon::State state) override {
        Q_UNUSED(mode);
        Q_UNUSED(state);
        painter->setRenderHint(QPainter::Antialiasing, true);
        m_painter(*painter, QRectF(rect));
    }
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override {
        QPixmap pixmap(size);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        paint(&painter, QRect(QPoint(0, 0), size), mode, state);
        return pixmap;
    }

private:
    Painter m_painter;
};

// Sessions are expected newest-first; group them by last activity and
// return the group keys in chronological order (newest group first).
QStringList orderedGroupKeys(const QVector<ChatSession *> &sessions) {
    QMap<QString, QString> keyToSort; // group key -> ISO sort key
    for (auto *session : sessions) {
        const QString key = SessionGrouper::groupKey(session->lastActivityAt());
        if (key.isEmpty())
            continue;
        // ISO dates sort chronologically; "today"/"yesterday" sort newest.
        QString sortKey;
        if (key == QLatin1String("today"))
            sortKey = QStringLiteral("9999");
        else if (key == QLatin1String("yesterday"))
            sortKey = QStringLiteral("9998");
        else
            sortKey = key.mid(key.indexOf(QLatin1Char(':')) + 1);
        if (!keyToSort.contains(key) || sortKey > keyToSort.value(key))
            keyToSort.insert(key, sortKey);
    }
    const QStringList keys(keyToSort.keyBegin(), keyToSort.keyEnd());
    QStringList sorted = keys;
    std::ranges::sort(sorted, [&keyToSort](const QString &a, const QString &b) {
        return keyToSort.value(a) > keyToSort.value(b);
    });
    return sorted;
}

// Builds the chat title as HTML with every occurrence of the search terms
// wrapped in a highlight span (the rest HTML-escaped). Returns an empty
// string when no term occurs in the title.
QString highlightedTitle(const QString &title, const QStringList &terms, const QPalette &pal) {
    QVector<QPair<int, int>> ranges;
    for (const QString &term : terms) {
        if (term.isEmpty())
            continue;
        int from = 0;
        while (true) {
            const qsizetype idx = title.indexOf(term, from, Qt::CaseInsensitive);
            if (idx < 0)
                break;
            ranges.append({static_cast<int>(idx), static_cast<int>(idx + term.size())});
            from = static_cast<int>(idx + term.size());
        }
    }
    if (ranges.isEmpty())
        return {};
    std::ranges::sort(ranges, [](const QPair<int, int> &a, const QPair<int, int> &b) {
        return a.first < b.first;
    });
    // Merge overlapping ranges so nested matches do not nest spans.
    QVector<QPair<int, int>> merged;
    for (const auto &range : ranges) {
        if (!merged.isEmpty() && range.first <= merged.last().second)
            merged.last().second = qMax(merged.last().second, range.second);
        else
            merged.append(range);
    }
    const QString bg = pal.color(QPalette::Highlight).name();
    const QString fg = pal.color(QPalette::HighlightedText).name();
    QString html;
    int pos = 0;
    for (const auto &range : merged) {
        html += title.mid(pos, range.first - pos).toHtmlEscaped();
        html += QStringLiteral("<span style=\"background-color:%1;color:%2;\">").arg(bg, fg) +
                title.mid(range.first, range.second - range.first).toHtmlEscaped() +
                QStringLiteral("</span>");
        pos = range.second;
    }
    html += title.mid(pos).toHtmlEscaped();
    return html;
}

// Item delegate that renders rich-text labels (the search highlight in chat
// titles) through a QTextDocument: Qt's default delegate draws item text as
// plain text, which would show the HTML markup literally. For rich-text
// items everything except the text is painted through the style with the
// text blanked out (QStyledItemDelegate::paint() cannot be reused here: it
// re-reads the raw text from the model in its own initStyleOption and would
// draw the markup literally on top of the rich text drawn below).
class SidebarItemDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override {
        QStyleOptionViewItem opt = option;
        initStyleOption(&opt, index);
        if (!Qt::mightBeRichText(opt.text)) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }
        const QString richText = opt.text;
        opt.text.clear();
        opt.features &= ~QStyleOptionViewItem::HasDisplay;
        const QWidget *widget = opt.widget;
        QStyle *style = widget ? widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, widget);
        const QRect textRect = style->subElementRect(QStyle::SE_ItemViewItemText, &opt, widget);
        if (textRect.isEmpty())
            return;
        const QColor textColor = (opt.state & QStyle::State_Selected)
                                     ? opt.palette.color(QPalette::HighlightedText)
                                     : opt.palette.color(QPalette::Text);
        QTextDocument doc;
        doc.setDefaultFont(opt.font);
        doc.setDefaultStyleSheet(QStringLiteral("body { color: %1; }").arg(textColor.name()));
        doc.setHtml(richText);
        doc.setTextWidth(textRect.width());
        const int docHeight = static_cast<int>(doc.size().height());
        painter->save();
        painter->setClipRect(textRect);
        painter->translate(textRect.left(),
                           textRect.top() + qMax(0, (textRect.height() - docHeight) / 2));
        doc.drawContents(painter);
        painter->restore();
    }
};

} // namespace

Sidebar::~Sidebar() = default;

Sidebar::Sidebar(QWidget *parent) : QWidget(parent) {
    // The widget tree (layout + QTreeWidget "tree" with its view properties)
    // lives in sidebar.ui so it can be edited in Qt Designer.
    m_ui = std::make_unique<Ui::Sidebar>();
    m_ui->setupUi(this);
    m_tree = m_ui->tree;

    // The spinner of running chats rotates continuously; started lazily in
    // setIndicators() so an idle sidebar keeps no timer running.
    m_spinnerTimer = new QTimer(this);
    m_spinnerTimer->setInterval(120);
    connect(m_spinnerTimer, &QTimer::timeout, this, &Sidebar::advanceSpinner);

    // The viewport accepts drops (not a .ui property); drops are handled in
    // eventFilter(): instead of moving items internally (which would corrupt
    // the section model), the drop is translated into the target
    // section/topic and emitted as sessionsDropped().
    m_tree->viewport()->setAcceptDrops(true);
    m_tree->viewport()->installEventFilter(this);

    // The search field above the tree filters the chat list: the text is
    // reported via searchTextChanged() (the main window runs the content
    // search in the database and calls setSearchResults() back); the tree
    // rebuilds filtered on every change, also when the field is cleared.
    m_ui->searchBox->addAction(
        themedIcon(QStringLiteral(":/resources/icons/edit-find-symbolic.svg")),
        QLineEdit::LeadingPosition);
    connect(m_ui->searchBox, &QLineEdit::textChanged, this, &Sidebar::onSearchTextChanged);
    // Rich-text labels (search highlights in chat titles) need a delegate
    // that renders them via QTextDocument.
    m_tree->setItemDelegate(new SidebarItemDelegate(m_tree));

    connect(m_tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *item) {
        if (!item)
            return;
        if (QApplication::keyboardModifiers() & (Qt::ControlModifier | Qt::ShiftModifier))
            return;
        if (item->data(0, kIsGroupRole).toBool()) {
            const QString topicId = item->data(0, kTopicIdRole).toString();
            if (topicId.isEmpty()) {
                if (item->data(0, kSectionRole).toString() == QLatin1String("topics")) {
                    m_selectedId = QUuid();
                    m_selectedTopicId.clear();
                    m_topicsOverviewSelected = true;
                    emit topicsOverviewRequested();
                }
                return;
            }
            m_topicsOverviewSelected = false;
            m_selectedId = QUuid();
            m_selectedTopicId = topicId;
            emit topicSelected(topicId);
            return;
        }
        const QUuid id(item->data(0, kSessionIdRole).toString());
        m_topicsOverviewSelected = false;
        m_selectedTopicId.clear();
        m_selectedId = id;
        emit sessionSelected(id);
    });
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, &Sidebar::showContextMenu);
    // The Delete key removes the selected chats while the tree has focus.
    auto *deleteShortcut = new QShortcut(QKeySequence(Qt::Key_Delete), m_tree);
    deleteShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(deleteShortcut, &QShortcut::activated, this, &Sidebar::requestDeleteSelected);
}

bool Sidebar::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_tree->viewport() && event->type() == QEvent::Drop) {
        auto *drop = dynamic_cast<QDropEvent *>(event);
        if (!drop) {
            event->ignore();
            return true;
        }
        auto *target = m_tree->itemAt(drop->position().toPoint());
        // Dropping onto a chat drops into its container group.
        if (target && !target->data(0, kIsGroupRole).toBool())
            target = target->parent();
        QList<QUuid> ids;
        QSet<QUuid> seen;
        const auto selected = m_tree->selectedItems();
        for (auto *item : selected) {
            if (item->data(0, kIsGroupRole).toBool())
                continue;
            const QUuid id(item->data(0, kSessionIdRole).toString());
            if (!id.isNull() && !seen.contains(id)) {
                seen.insert(id);
                ids.append(id);
            }
        }
        const QString section = target ? sectionOf(target) : QString();
        if (!target || ids.isEmpty() || section.isEmpty()) {
            drop->ignore();
            return true;
        }
        drop->accept();
        // The tree's own drop handling never runs, but QAbstractItemView::
        // startDrag() still treats the drag as an internal move: once
        // QDrag::exec() returns a MoveAction it deletes the selected rows from
        // the view's model (clearOrRemove()). Rebuilding the tree inside this
        // event would make those rows the freshly built ones, so the dropped
        // chat would vanish until the next restart. Emitting after the drag
        // has finished lets that bookkeeping hit the items it means to remove.
        const QString topicId = target->data(0, kTopicIdRole).toString();
        QTimer::singleShot(0, this, [this, ids, section, topicId]() {
            emit sessionsDropped(ids, section, topicId);
        });
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

void Sidebar::setSessions(const QVector<ChatSession *> &sessions) {
    m_sessions = sessions;
    rebuildTree();
}

void Sidebar::setTopics(const QVector<StoredTopic> &topics) {
    m_topics = topics;
    if (!m_selectedTopicId.isEmpty() &&
        std::ranges::none_of(
            m_topics, [this](const StoredTopic &topic) { return topic.id == m_selectedTopicId; }))
        m_selectedTopicId.clear();
    rebuildTree();
}

void Sidebar::onSearchTextChanged(const QString &text) {
    m_searchQuery = text;
    emit searchTextChanged(text);
    rebuildTree();
}

void Sidebar::setSearchResults(const QSet<QUuid> &matchingIds) {
    m_searchMatchIds = matchingIds;
    if (searchActive())
        rebuildTree();
}

bool Sidebar::searchActive() const {
    return !m_searchQuery.trimmed().isEmpty();
}

void Sidebar::focusSearchBox() {
    m_ui->searchBox->setFocus(Qt::ShortcutFocusReason);
    m_ui->searchBox->selectAll();
}

QStringList Sidebar::searchTerms() const {
    return m_searchQuery.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
}

QList<QUuid> Sidebar::visibleSessionIds() const {
    QList<QUuid> ids;
    const std::function<void(const QTreeWidgetItem *)> walk = [&](const QTreeWidgetItem *item) {
        if (!item->data(0, kIsGroupRole).toBool()) {
            const QUuid id(item->data(0, kSessionIdRole).toString());
            if (!id.isNull())
                ids.append(id);
            return;
        }
        for (int i = 0; i < item->childCount(); ++i)
            walk(item->child(i));
    };
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
        walk(m_tree->topLevelItem(i));
    return ids;
}

QStringList Sidebar::collectExpandedKeys() const {
    // Remembers which group items were expanded so a rebuild keeps the state.
    QStringList expandedKeys;
    const std::function<void(const QTreeWidgetItem *)> collectExpanded =
        [&](const QTreeWidgetItem *item) {
            if (item->data(0, kIsGroupRole).toBool() && item->isExpanded())
                expandedKeys.push_back(item->data(0, kSessionIdRole).toString());
            for (int i = 0; i < item->childCount(); ++i)
                collectExpanded(item->child(i));
        };
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
        collectExpanded(m_tree->topLevelItem(i));
    return expandedKeys;
}

void Sidebar::partitionSessions(QVector<ChatSession *> &pinned, QVector<ChatSession *> &deleted,
                                QVector<ChatSession *> &dated,
                                QHash<QString, QVector<ChatSession *>> &byTopic) const {
    // Deleted chats only appear under "Deleted", chats in a topic only under
    // that topic, pinned chats only under "Pinned" (never in the date-based
    // groups).
    QSet<QString> topicIds;
    for (const auto &topic : m_topics)
        topicIds.insert(topic.id);
    for (auto *session : m_sessions) {
        if (session->deletedAt().isValid()) {
            deleted.push_back(session);
        } else if (!session->topicId().isEmpty() && topicIds.contains(session->topicId())) {
            auto it = byTopic.find(session->topicId());
            if (it == byTopic.end())
                it = byTopic.insert(session->topicId(), {});
            it->push_back(session);
        } else if (session->pinned()) {
            pinned.push_back(session);
        } else {
            dated.push_back(session);
        }
    }
    const auto byActivityDesc = [](QVector<ChatSession *> &chats) {
        std::ranges::sort(chats, [](const ChatSession *a, const ChatSession *b) {
            return a->lastActivityAt() > b->lastActivityAt();
        });
    };
    byActivityDesc(pinned);
    std::ranges::sort(deleted, [](const ChatSession *a, const ChatSession *b) {
        return a->deletedAt() > b->deletedAt();
    });
    for (auto &chats : byTopic)
        byActivityDesc(chats);
}

QTreeWidgetItem *Sidebar::makeSection(const QString &key, const QString &label,
                                      const QString &iconPath, bool expanded) {
    auto *section = new QTreeWidgetItem(m_tree);
    section->setText(0, label);
    section->setData(0, kSessionIdRole, key);
    section->setData(0, kIsGroupRole, true);
    section->setData(0, kSectionRole, key);
    section->setIcon(0, themedIcon(iconPath));
    QFont sectionFont = section->font(0);
    sectionFont.setBold(true);
    section->setFont(0, sectionFont);
    section->setExpanded(expanded);
    return section;
}

void Sidebar::buildDateSection(QTreeWidgetItem *dateSection, const QVector<ChatSession *> &dated,
                               bool firstBuild, const QStringList &expandedKeys, bool filtering) {
    // Month nodes are created on demand while walking the day groups; the
    // groups arrive newest first, so a month is created right before its
    // newest day.
    QHash<QString, QTreeWidgetItem *> monthItems;
    const auto makeGroupItem = [](QTreeWidgetItem *parent, const QString &key) {
        auto *item = new QTreeWidgetItem(parent);
        item->setText(0, SessionGrouper::groupLabel(key));
        item->setData(0, kSessionIdRole, key);
        item->setData(0, kIsGroupRole, true);
        item->setData(0, kSectionRole, QStringLiteral("time"));
        QFont font = item->font(0);
        font.setBold(true);
        item->setFont(0, font);
        return item;
    };
    for (const auto &key : orderedGroupKeys(dated)) {
        QTreeWidgetItem *parent = dateSection;
        // Days older than the weekday window are listed under their month.
        const QString monthKey = SessionGrouper::parentGroupKey(key);
        if (!monthKey.isEmpty()) {
            auto it = monthItems.find(monthKey);
            if (it == monthItems.end()) {
                auto *month = makeGroupItem(dateSection, monthKey);
                // Past months start collapsed like every other group; while a
                // search is active, groups with hits are expanded.
                month->setExpanded(filtering || expandedKeys.contains(monthKey));
                it = monthItems.insert(monthKey, month);
            }
            parent = *it;
        }
        auto *group = makeGroupItem(parent, key);
        // On the first build only "Today" is expanded; afterwards the user's
        // expand state is preserved exactly. While a search is active, groups
        // with hits are always expanded.
        group->setExpanded(filtering || expandedKeys.contains(key) ||
                           (firstBuild && key == QLatin1String("today")));
        for (auto *session : dated) {
            if (SessionGrouper::groupKey(session->lastActivityAt()) != key)
                continue;
            makeChatItem(group, session);
        }
    }
}

void Sidebar::buildTopicsSection(QTreeWidgetItem *topicsSection,
                                 const QHash<QString, QVector<ChatSession *>> &byTopic,
                                 bool firstBuild, const QStringList &expandedKeys, bool filtering) {
    for (const auto &topic : m_topics) {
        // While a search is active, topics without a matching chat are
        // hidden (they were removed from byTopic by the caller).
        if (filtering && !byTopic.contains(topic.id))
            continue;
        auto *topicItem = new QTreeWidgetItem(topicsSection);
        topicItem->setText(0, topic.name);
        topicItem->setData(0, kSessionIdRole, topic.id);
        topicItem->setData(0, kIsGroupRole, true);
        topicItem->setData(0, kSectionRole, QStringLiteral("topics"));
        topicItem->setData(0, kTopicIdRole, topic.id);
        topicItem->setIcon(
            0, themedIcon(QStringLiteral(":/resources/icons/document-open-folder-symbolic.svg")));
        topicItem->setToolTip(0, topic.name);
        QFont topicFont = topicItem->font(0);
        topicFont.setBold(true);
        topicItem->setFont(0, topicFont);
        // On the first build topics are expanded so their chats are
        // visible; afterwards the user's expand state is preserved. While
        // a search is active, topics with hits are always expanded.
        topicItem->setExpanded(filtering || firstBuild || expandedKeys.contains(topic.id));
        for (auto *session : byTopic.value(topic.id))
            makeChatItem(topicItem, session);
    }
}

void Sidebar::rebuildTree() {
    QUuid current = currentSessionId();
    // A search may have hidden the selected chat; keep it selected so
    // resetting the search shows it again.
    if (current.isNull())
        current = m_selectedId;
    const QString currentTopic = m_selectedTopicId;
    const bool firstBuild = m_tree->topLevelItemCount() == 0;
    const QStringList expandedKeys = collectExpandedKeys();
    const bool filtering = searchActive();

    QVector<ChatSession *> pinned;
    QVector<ChatSession *> deleted;
    QVector<ChatSession *> dated;
    QHash<QString, QVector<ChatSession *>> byTopic;
    partitionSessions(pinned, deleted, dated, byTopic);

    // While a search is active, drop the chats without a match up front;
    // sections and groups left without chats are not created at all.
    const auto filterList = [this, filtering](QVector<ChatSession *> &chats) {
        if (!filtering)
            return;
        const auto removed = std::ranges::remove_if(chats, [this](const ChatSession *session) {
            return !m_searchMatchIds.contains(session->id());
        });
        chats.erase(removed.begin(), removed.end());
    };
    filterList(pinned);
    filterList(deleted);
    filterList(dated);
    for (auto it = byTopic.begin(); it != byTopic.end();) {
        filterList(it.value());
        if (it.value().isEmpty())
            it = byTopic.erase(it);
        else
            ++it;
    }

    m_tree->clear();

    // On the first build the sections are expanded, except "Deleted" (a
    // deleted chat must never make it expand automatically); afterwards the
    // user's expand state is preserved exactly. While a search is active,
    // every section with hits is expanded.
    const auto sectionExpanded = [&](const QString &key) {
        if (filtering)
            return true;
        return firstBuild ? key != QLatin1String("deleted") : expandedKeys.contains(key);
    };

    if (!filtering || !pinned.isEmpty()) {
        auto *pinnedSection = makeSection(QStringLiteral("pinned"), tr("Pinned"),
                                          QStringLiteral(":/resources/icons/pin-symbolic.svg"),
                                          sectionExpanded(QStringLiteral("pinned")));
        for (auto *session : pinned)
            makeChatItem(pinnedSection, session);
    }

    if (!filtering || !byTopic.isEmpty()) {
        auto *topicsSection =
            makeSection(QStringLiteral("topics"), tr("Topic"),
                        QStringLiteral(":/resources/icons/document-open-folder-symbolic.svg"),
                        sectionExpanded(QStringLiteral("topics")));
        buildTopicsSection(topicsSection, byTopic, firstBuild, expandedKeys, filtering);
    }

    if (!filtering || !dated.isEmpty()) {
        auto *dateSection = makeSection(QStringLiteral("date"), tr("Date"),
                                        QStringLiteral(":/resources/icons/date-symbolic.svg"),
                                        sectionExpanded(QStringLiteral("date")));
        buildDateSection(dateSection, dated, firstBuild, expandedKeys, filtering);
    }

    if (!filtering || !deleted.isEmpty()) {
        auto *deletedSection =
            makeSection(QStringLiteral("deleted"), tr("Deleted"),
                        QStringLiteral(":/resources/icons/delete-symbolic-sidebar.svg"),
                        sectionExpanded(QStringLiteral("deleted")));
        for (auto *session : deleted)
            makeChatItem(deletedSection, session);
    }

    restoreSelection(current, currentTopic);
    applyIndicators();
}

void Sidebar::restoreSelection(const QUuid &current, const QString &currentTopic) {
    if (!current.isNull()) {
        selectSession(current);
        return;
    }
    if (!currentTopic.isEmpty()) {
        selectTopic(currentTopic);
        return;
    }
    if (m_topicsOverviewSelected)
        selectTopicsOverview();
}

void Sidebar::addMoveToTopicSubmenu(QMenu *menu, const QUuid &chatId,
                                    const QString &currentTopicId) {
    // Second level of the context menu: one entry per available topic.
    QMenu *submenu = menu->addMenu(tr("Move to topic"));
    for (const auto &topic : m_topics) {
        QAction *action = submenu->addAction(topic.name);
        if (topic.id == currentTopicId)
            action->setEnabled(false); // already in this topic
        connect(action, &QAction::triggered, this,
                [this, chatId, id = topic.id]() { emit sessionMoveToTopicRequested(chatId, id); });
    }
    if (m_topics.isEmpty())
        submenu->setEnabled(false);
}

void Sidebar::showContextMenu(const QPoint &pos) {
    auto *item = m_tree->itemAt(pos);
    if (!item)
        return;
    // Right-clicking an item outside the selection selects only that
    // item; right-clicking a selected item keeps the multi-selection.
    // (setCurrentItem alone does not clear the selection in
    // ExtendedSelection mode.)
    if (!item->isSelected()) {
        m_tree->clearSelection();
        m_tree->setCurrentItem(item);
    }
    const bool isChat = !item->data(0, kIsGroupRole).toBool();
    const QString section = sectionOf(item);
    const QString itemTopicId = item->data(0, kTopicIdRole).toString();

    QMenu menu(this);
    if (isChat)
        populateChatMenu(menu, item, section);
    else if (!itemTopicId.isEmpty())
        populateTopicMenu(menu, itemTopicId);
    else if (section == QLatin1String("topics"))
        populateTopicsHeaderMenu(menu);
    else if (section == QLatin1String("deleted"))
        populateDeletedHeaderMenu(menu, item);
    else
        populateSectionMenu(menu);
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

// Chat entries: Pin/Unpin, Rename, Move to topic (submenu) and Delete —
// chats inside a topic additionally get "Remove from topic", deleted chats
// get Restore / Permanently delete (plus Rename and Move to topic).
void Sidebar::populateChatMenu(QMenu &menu, const QTreeWidgetItem *item, const QString &section) {
    const QUuid chatId(item->data(0, kSessionIdRole).toString());
    const bool pinState = item->data(0, kPinnedRole).toBool();
    const QString chatTopicId = item->data(0, kTopicIdRole).toString();
    if (section == QLatin1String("deleted")) {
        QAction *renameAction = menu.addAction(tr("Rename"));
        connect(renameAction, &QAction::triggered, this,
                [this, chatId]() { emit sessionRenameRequested(chatId); });
        addMoveToTopicSubmenu(&menu, chatId, chatTopicId);
        menu.addSeparator();
        const QList<QUuid> targets = selectedDeletedSessionIds(item);
        QAction *restoreAction = menu.addAction(tr("Restore"));
        connect(restoreAction, &QAction::triggered, this,
                [this, targets]() { emit sessionRestoreRequested(targets); });
        QAction *permanentAction = menu.addAction(tr("Permanently delete"));
        connect(permanentAction, &QAction::triggered, this,
                [this, targets]() { emit sessionPermanentDeleteRequested(targets); });
        return;
    }
    QAction *pinAction = menu.addAction(pinState ? tr("Unpin chat") : tr("Pin chat"));
    connect(pinAction, &QAction::triggered, this,
            [this, chatId, pinState]() { emit sessionPinToggled(chatId, !pinState); });
    QAction *renameAction = menu.addAction(tr("Rename"));
    connect(renameAction, &QAction::triggered, this,
            [this, chatId]() { emit sessionRenameRequested(chatId); });
    addMoveToTopicSubmenu(&menu, chatId, chatTopicId);
    if (section == QLatin1String("topics")) {
        QAction *removeAction = menu.addAction(tr("Remove from topic"));
        connect(removeAction, &QAction::triggered, this,
                [this, chatId]() { emit sessionRemoveFromTopicRequested(chatId); });
    }
    QAction *deleteAction = menu.addAction(tr("Delete chat"));
    // Running, unread and already deleted chats can never be deleted.
    deleteAction->setEnabled(!deletableSelectedSessionIds().isEmpty());
    connect(deleteAction, &QAction::triggered, this,
            [this]() { emit sessionDeleteRequested(deletableSelectedSessionIds()); });
}

// A topic item: start a chat, create a topic, or rename/delete this one.
void Sidebar::populateTopicMenu(QMenu &menu, const QString &topicId) {
    QAction *newChatAction = menu.addAction(tr("New Chat"));
    connect(newChatAction, &QAction::triggered, this,
            [this, topicId]() { emit topicNewChatRequested(topicId); });
    menu.addSeparator();
    QAction *createAction = menu.addAction(tr("New topic"));
    connect(createAction, &QAction::triggered, this, [this]() { emit topicCreateRequested(); });
    QAction *renameAction = menu.addAction(tr("Rename topic"));
    connect(renameAction, &QAction::triggered, this,
            [this, topicId]() { emit topicRenameRequested(topicId); });
    QAction *deleteAction = menu.addAction(tr("Delete topic"));
    connect(deleteAction, &QAction::triggered, this,
            [this, topicId]() { emit topicDeleteRequested(topicId); });
}

// The "Topic" section header: create a new topic.
void Sidebar::populateTopicsHeaderMenu(QMenu &menu) {
    QAction *createAction = menu.addAction(tr("New topic"));
    connect(createAction, &QAction::triggered, this, [this]() { emit topicCreateRequested(); });
}

// The "Deleted" section header: restore or permanently delete the selected
// deleted chats.
void Sidebar::populateDeletedHeaderMenu(QMenu &menu, const QTreeWidgetItem *item) {
    const QList<QUuid> targets = selectedDeletedSessionIds(item);
    QAction *restoreAction = menu.addAction(tr("Restore"));
    connect(restoreAction, &QAction::triggered, this,
            [this, targets]() { emit sessionRestoreRequested(targets); });
    QAction *permanentAction = menu.addAction(tr("Permanently delete"));
    connect(permanentAction, &QAction::triggered, this,
            [this, targets]() { emit sessionPermanentDeleteRequested(targets); });
}

// Section headers ("Pinned"/"Date") and time groups: delete the selected
// chats.
void Sidebar::populateSectionMenu(QMenu &menu) {
    QAction *deleteAction = menu.addAction(tr("Delete chat"));
    deleteAction->setEnabled(!deletableSelectedSessionIds().isEmpty());
    connect(deleteAction, &QAction::triggered, this,
            [this]() { emit sessionDeleteRequested(deletableSelectedSessionIds()); });
}

QTreeWidgetItem *Sidebar::makeChatItem(QTreeWidgetItem *parent, const ChatSession *session) {
    auto *item = new QTreeWidgetItem(parent);
    item->setData(0, kSessionIdRole, session->id().toString());
    item->setData(0, kIsGroupRole, false);
    item->setData(0, kPinnedRole, session->pinned());
    item->setData(0, kTopicIdRole, session->topicId());
    item->setData(0, kTitleRole, session->title());
    // While a search is active, occurrences of the terms in the title are
    // highlighted (rich text; rendered by SidebarItemDelegate). The plain
    // title stays in kTitleRole (tooltips must not show markup).
    const QString highlighted =
        searchActive() ? highlightedTitle(session->title(), searchTerms(), palette()) : QString();
    item->setText(0, highlighted.isEmpty() ? session->title() : highlighted);
    item->setToolTip(0, session->title());
    return item;
}

void Sidebar::collectChatIds(const QTreeWidgetItem *item, QSet<QUuid> &ids) const {
    if (!item->data(0, kIsGroupRole).toBool()) {
        ids.insert(QUuid(item->data(0, kSessionIdRole).toString()));
        return;
    }
    for (int i = 0; i < item->childCount(); ++i)
        collectChatIds(item->child(i), ids);
}

void Sidebar::selectSession(const QUuid &id) {
    const std::function<QTreeWidgetItem *(QTreeWidgetItem *)> find = [&](QTreeWidgetItem *parent) {
        for (int i = 0; i < parent->childCount(); ++i) {
            auto *child = parent->child(i);
            if (!child->data(0, kIsGroupRole).toBool() &&
                QUuid(child->data(0, kSessionIdRole).toString()) == id)
                return child;
            if (auto *nested = find(child))
                return nested;
        }
        return static_cast<QTreeWidgetItem *>(nullptr);
    };
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        if (auto *item = find(m_tree->topLevelItem(i))) {
            // With ExtendedSelection setCurrentItem() does not clear the
            // previous selection (unlike SingleSelection), so clear it
            // explicitly: switching chats must show exactly one selected.
            m_tree->clearSelection();
            // Auto-scroll is disabled while selecting: scrollTo() would
            // expand collapsed ancestors of the item (e.g. a chat that just
            // moved into "Deleted" must not expand that section).
            const bool autoScroll = m_tree->hasAutoScroll();
            m_tree->setAutoScroll(false);
            m_tree->setCurrentItem(item);
            m_tree->setAutoScroll(autoScroll);
            m_topicsOverviewSelected = false;
            m_selectedTopicId.clear();
            m_selectedId = id;
            return;
        }
    }
}

void Sidebar::selectTopic(const QString &topicId) {
    const auto items =
        m_tree->findItems(QStringLiteral("*"), Qt::MatchWildcard | Qt::MatchRecursive, 0);
    for (auto *item : items) {
        if (!item->data(0, kIsGroupRole).toBool() ||
            item->data(0, kTopicIdRole).toString() != topicId)
            continue;
        m_tree->clearSelection();
        const bool autoScroll = m_tree->hasAutoScroll();
        m_tree->setAutoScroll(false);
        m_tree->setCurrentItem(item);
        m_tree->setAutoScroll(autoScroll);
        m_topicsOverviewSelected = false;
        m_selectedId = QUuid();
        m_selectedTopicId = topicId;
        return;
    }
}

void Sidebar::selectTopicsOverview() {
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem *item = m_tree->topLevelItem(i);
        if (item->data(0, kSessionIdRole).toString() != QLatin1String("topics"))
            continue;
        m_tree->clearSelection();
        const bool autoScroll = m_tree->hasAutoScroll();
        m_tree->setAutoScroll(false);
        m_tree->setCurrentItem(item);
        m_tree->setAutoScroll(autoScroll);
        m_selectedId = QUuid();
        m_selectedTopicId.clear();
        m_topicsOverviewSelected = true;
        return;
    }
}

QUuid Sidebar::currentSessionId() const {
    auto *item = m_tree->currentItem();
    if (!item || item->data(0, kIsGroupRole).toBool())
        return {};
    return QUuid(item->data(0, kSessionIdRole).toString());
}

QList<QUuid> Sidebar::selectedSessionIds() const {
    QSet<QUuid> ids;
    const auto selected = m_tree->selectedItems();
    for (const auto *item : selected)
        collectChatIds(item, ids);
    return {ids.begin(), ids.end()};
}

QList<QUuid> Sidebar::selectedDeletedSessionIds(const QTreeWidgetItem *clicked) const {
    QSet<QUuid> ids;
    const auto selected = m_tree->selectedItems();
    for (const auto *item : selected) {
        if (!item->data(0, kIsGroupRole).toBool() && sectionOf(item) == QLatin1String("deleted"))
            ids.insert(QUuid(item->data(0, kSessionIdRole).toString()));
    }
    if (ids.isEmpty() && clicked && !clicked->data(0, kIsGroupRole).toBool() &&
        sectionOf(clicked) == QLatin1String("deleted"))
        ids.insert(QUuid(clicked->data(0, kSessionIdRole).toString()));
    return {ids.begin(), ids.end()};
}

QList<QUuid> Sidebar::deletableSelectedSessionIds() const {
    // Finds the tree item of a chat by its session-id role (findItems would
    // match the display text instead).
    const std::function<QTreeWidgetItem *(QTreeWidgetItem *, const QString &)> findItem =
        [&](QTreeWidgetItem *parent, const QString &idString) {
            for (int i = 0; i < parent->childCount(); ++i) {
                auto *child = parent->child(i);
                if (child->data(0, kSessionIdRole).toString() == idString)
                    return child;
                if (auto *nested = findItem(child, idString))
                    return nested;
            }
            return static_cast<QTreeWidgetItem *>(nullptr);
        };
    QList<QUuid> ids = selectedSessionIds();
    const auto removed = std::ranges::remove_if(ids, [&](const QUuid &id) {
        if (m_running.contains(id) || m_unread.contains(id))
            return true;
        // Already deleted chats are not deleted again; they are restored or
        // permanently deleted via their own context-menu entries.
        QTreeWidgetItem *found = nullptr;
        for (int i = 0; i < m_tree->topLevelItemCount() && !found; ++i)
            found = findItem(m_tree->topLevelItem(i), id.toString());
        return found && sectionOf(found) == QLatin1String("deleted");
    });
    ids.erase(removed.begin(), removed.end());
    return ids;
}

void Sidebar::requestDeleteSelected() {
    const QList<QUuid> deletable = deletableSelectedSessionIds();
    if (!deletable.isEmpty())
        emit sessionDeleteRequested(deletable);
}

void Sidebar::setIndicators(const QSet<QUuid> &running, const QSet<QUuid> &unread,
                            const QSet<QUuid> &drafts) {
    m_running = running;
    m_unread = unread;
    m_drafts = drafts;
    if (!m_running.isEmpty())
        m_spinnerTimer->start();
    else
        m_spinnerTimer->stop();
    applyIndicators();
}

void Sidebar::applyIndicators() {
    const std::function<void(QTreeWidgetItem *)> walk = [&](QTreeWidgetItem *item) {
        if (item->data(0, kIsGroupRole).toBool()) {
            for (int i = 0; i < item->childCount(); ++i)
                walk(item->child(i));
            return;
        }
        const QUuid id(item->data(0, kSessionIdRole).toString());
        QIcon icon;
        QStringList state;
        if (m_running.contains(id)) {
            icon = spinnerIcon();
            state << tr("generating");
        }
        if (m_unread.contains(id)) {
            if (icon.isNull())
                icon = unreadDotIcon();
            state << tr("unread messages");
        }
        if (m_drafts.contains(id)) {
            if (icon.isNull())
                icon = draftIcon();
            state << tr("unsent draft");
        }
        item->setIcon(0, icon);
        // The tooltip uses the plain title (kTitleRole): the item text may
        // be rich text while a search highlights it.
        const QString plainTitle = item->data(0, kTitleRole).toString();
        item->setToolTip(0, state.isEmpty() ? plainTitle
                                            : plainTitle + QLatin1String(" \u2014 ") +
                                                  state.join(QLatin1String(", ")));
    };
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
        walk(m_tree->topLevelItem(i));
}

void Sidebar::advanceSpinner() {
    m_spinnerAngle = (m_spinnerAngle + 45) % 360;
    applyIndicators();
}

QIcon Sidebar::spinnerIcon() const {
    // Breeze-style loading spinner: a thick arc sweeping most of the circle,
    // rotating with the timer.
    const QPen pen(palette().color(QPalette::Text), 2.4, Qt::SolidLine, Qt::RoundCap);
    const int angle = m_spinnerAngle;
    return QIcon(new VectorIconEngine([pen, angle](QPainter &painter, const QRectF &rect) {
        // The pen width scales with the icon so the spinner keeps its look
        // at every size; the arc leaves a gap that rotates with the timer.
        QPen scaled = pen;
        scaled.setWidthF(pen.widthF() * (rect.width() / 16.0));
        painter.setPen(scaled);
        const QRectF circle = rect.marginsRemoved(QMarginsF(
            rect.width() * 0.14, rect.height() * 0.14, rect.width() * 0.14, rect.height() * 0.14));
        painter.drawArc(circle, -angle * 16, 300 * 16);
    }));
}

QIcon Sidebar::draftIcon() {
    // Unsaved composer draft: the Breeze "edit-entry-symbolic" icon,
    // recolored to the palette text color so it stays visible in dark mode.
    return themedIcon(QStringLiteral(":/resources/icons/edit-entry-symbolic.svg"));
}

QIcon Sidebar::unreadDotIcon() const {
    // Unread badge: a filled circle in the theme's highlight color.
    const QBrush brush(palette().color(QPalette::Highlight));
    return QIcon(new VectorIconEngine([brush](QPainter &painter, const QRectF &rect) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(brush);
        painter.drawEllipse(rect.center(), rect.width() * 0.25, rect.height() * 0.25);
    }));
}

} // namespace okapi
