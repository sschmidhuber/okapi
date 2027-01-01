#include "core/chatsession.h"
#include "core/sessiongrouper.h"
#include "ui/sidebar.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDropEvent>
#include <QImage>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QPushButton>
#include <QSignalSpy>
#include <QStyleOptionViewItem>
#include <QTimer>
#include <QTreeWidget>
#include <QtTest>

#include <memory>

using namespace okapi;

namespace {

constexpr auto kIsGroupRole = Qt::UserRole + 1;
constexpr auto kTopicIdRole = Qt::UserRole + 4;

std::unique_ptr<ChatSession> makeSession(const QString &title, const QDateTime &activity) {
    auto session = std::make_unique<ChatSession>(title, QStringLiteral("backend"));
    session->setLastActivityAt(activity);
    return session;
}

QTreeWidgetItem *groupItem(QTreeWidget *tree, const QDateTime &activity) {
    const QString label = SessionGrouper::groupLabel(
        SessionGrouper::groupKey(activity, QDateTime::currentDateTime()));
    // Time groups are nested below the "Date" section, so search recursively.
    const auto items = tree->findItems(label, Qt::MatchExactly | Qt::MatchRecursive, 0);
    return items.isEmpty() ? nullptr : items.first();
}

// Top-level section ("Pinned"/"Date"/"Topic"/"Deleted") by its object key
// stored in the session-id role.
QTreeWidgetItem *sectionItem(QTreeWidget *tree, const QString &key) {
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        auto *item = tree->topLevelItem(i);
        if (item->data(0, Qt::UserRole).toString() == key)
            return item;
    }
    return nullptr;
}

// A topic item under the "Topic" section, by its topic id.
QTreeWidgetItem *topicItem(QTreeWidget *tree, const QString &topicId) {
    const auto items =
        tree->findItems(QStringLiteral("*"), Qt::MatchWildcard | Qt::MatchRecursive, 0);
    for (auto *item : items) {
        if (item->data(0, kIsGroupRole).toBool() &&
            item->data(0, kTopicIdRole).toString() == topicId)
            return item;
    }
    return nullptr;
}

// The tree item of a chat, by its session id.
QTreeWidgetItem *chatItem(QTreeWidget *tree, const QUuid &id) {
    const auto items =
        tree->findItems(QStringLiteral("*"), Qt::MatchWildcard | Qt::MatchRecursive, 0);
    for (auto *item : items) {
        if (!item->data(0, kIsGroupRole).toBool() &&
            item->data(0, Qt::UserRole).toString() == id.toString())
            return item;
    }
    return nullptr;
}

// Opens the context menu at item and triggers the action at the given path
// (e.g. {"Move to topic", "Research"} for a submenu entry). Returns the
// triggered action, or nullptr when the menu or the path was not found.
// The menu is a child of the sidebar, so it is found via findChild() even
// before the popup is shown.
QAction *triggerContextMenuAction(QWidget *sidebar, QTreeWidget *tree, QTreeWidgetItem *item,
                                  const QStringList &path) {
    QAction *triggered = nullptr;
    QTimer::singleShot(0, [sidebar, &triggered, path]() {
        auto *menu = sidebar->findChild<QMenu *>();
        if (!menu)
            return;
        QMenu *current = menu;
        QAction *action = nullptr;
        for (const QString &text : path) {
            action = nullptr;
            const auto actions = current->actions();
            for (auto *a : actions) {
                if (a->text() == text) {
                    action = a;
                    break;
                }
            }
            if (!action)
                return;
            if (action->menu())
                current = action->menu();
        }
        if (action) {
            triggered = action;
            if (current == menu) {
                // Activate the action the way the keyboard would, so exec()
                // returns it as the picked action.
                menu->setActiveAction(action);
                QTest::keyClick(menu, Qt::Key_Return);
            } else {
                // Submenu entry: its triggered() signal is connected
                // directly, so trigger it and close the menu to end exec().
                action->trigger();
                menu->close();
            }
        }
    });
    emit tree->customContextMenuRequested(tree->visualItemRect(item).center());
    return triggered;
}

// Opens the context menu at item and looks up the action at the given path
// (e.g. {"Move to topic", "Research"}). Returns whether the action exists;
// when enabledOut is given, it receives the action's enabled state. The
// state is read while the menu is still open (the QMenu is stack-allocated
// in showContextMenu, so the action pointer would dangle afterwards).
bool contextMenuAction(QWidget *sidebar, QTreeWidget *tree, QTreeWidgetItem *item,
                       const QStringList &path, bool *enabledOut = nullptr) {
    bool found = false;
    bool actionEnabled = false;
    QTimer::singleShot(0, [sidebar, &found, &actionEnabled, path]() {
        auto *menu = sidebar->findChild<QMenu *>();
        if (!menu)
            return;
        QMenu *current = menu;
        QAction *action = nullptr;
        for (const QString &text : path) {
            action = nullptr;
            const auto actions = current->actions();
            for (auto *a : actions) {
                if (a->text() == text) {
                    action = a;
                    break;
                }
            }
            if (!action)
                break;
            if (action->menu())
                current = action->menu();
        }
        if (action) {
            found = true;
            actionEnabled = action->isEnabled();
        }
        // Dismiss the menu without picking anything (close() ends exec()).
        menu->close();
    });
    emit tree->customContextMenuRequested(tree->visualItemRect(item).center());
    if (enabledOut)
        *enabledOut = actionEnabled;
    return found;
}

// Feeds a synthetic drop at target (with chat selected) into the sidebar's
// viewport event filter, which translates it into sessionsDropped(). The
// signal is emitted after the drop event was handled (the view's post-drag
// cleanup must not hit a tree that was already rebuilt), so the helper waits
// for it.
void dropOn(Sidebar &sidebar, QTreeWidget *tree, QTreeWidgetItem *chat, QTreeWidgetItem *target) {
    chat->setSelected(true);
    tree->setCurrentItem(chat);
    QMimeData mimeData;
    QDropEvent event(tree->visualItemRect(target).center(), Qt::MoveAction, &mimeData,
                     Qt::LeftButton, Qt::NoModifier);
    sidebar.eventFilter(tree->viewport(), &event);
    QCoreApplication::processEvents();
}

int countChatItems(QTreeWidget *tree) {
    int count = 0;
    const auto items =
        tree->findItems(QStringLiteral("*"), Qt::MatchWildcard | Qt::MatchRecursive, 0);
    for (const auto *item : items) {
        if (!item->data(0, Qt::UserRole + 1).toBool())
            ++count;
    }
    return count;
}

} // namespace

class TestSidebar : public QObject {
    Q_OBJECT

private slots:
    void firstBuildExpandsOnlyToday();
    void dateSectionListsDaysUnderTheirMonth();
    void currentMonthDaysStayBelowDate();
    void rebuildPreservesExpandState();
    void collapsingAllGroupsStaysCollapsed();
    void currentSessionIdIsNullForGroupItems();
    void emptySessionsClearTree();
    void sidebarHasNoToolbarButtons();
    void indicatorsBadgeRunningAndUnreadChats();
    void indicatorsBadgeDraftChats();
    void pinnedAndDeletedSections();
    void topicsSectionListsChatsUnderTheirTopic();
    void deletedSectionNotExpandedOnFirstBuildOrAfterDelete();
    void contextMenuTopicHeaderCreatesTopic();
    void contextMenuTopicItemRenamesAndDeletes();
    void contextMenuTopicItemStartsNewChat();
    void contextMenuChatInTopic();
    void contextMenuChatInDateAndPinnedHasRenameAndMoveToTopic();
    void contextMenuChatInDeleted();
    void moveToTopicSubmenuListsTopicsAndDisablesCurrent();
    void dropChatOntoSectionsAndTopics();
    void deletableSelectionExcludesDeletedChats();
    void multiSelectionViaCtrlAndShiftClick();
    void selectedGroupExpandsToItsChats();
    void deletableSelectionExcludesRunningAndUnread();
    void deleteKeyEmitsDeletableSelection();
    void selectSessionClearsMultiSelection();
    void topicSelectionIsExclusiveAndSurvivesRebuildsAndSearch();
    void topicsHeaderClickOpensOverviewAndSurvivesRebuilds();
    void searchHighlightRendersWithoutRawMarkup();
    void searchFiltersTreeExpandsHitsAndHidesRest();
    void searchHighlightsTitleMatches();
    void searchContentMatchShowsChatWithoutTitleMatch();
    void searchWithoutMatchesHidesEverything();
    void clearingSearchRestoresTreeAndKeepsSelection();
    void visibleSessionIdsFollowsTreeOrderAndFilter();
};

void TestSidebar::firstBuildExpandsOnlyToday() {
    const QDateTime now = QDateTime::currentDateTime();
    auto today = makeSession(QStringLiteral("today chat"), now);
    auto yesterday = makeSession(QStringLiteral("yesterday chat"), now.addDays(-1));
    // Four days ago is still a weekday group directly below "Date".
    auto lastWeek = makeSession(QStringLiteral("old chat"), now.addDays(-4));
    const QVector<ChatSession *> sessions{today.get(), yesterday.get(), lastWeek.get()};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions(sessions);

    // The four top-level sections are always present, in this order.
    QCOMPARE(tree->topLevelItemCount(), 4);
    QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("Pinned"));
    QCOMPARE(tree->topLevelItem(1)->text(0), QStringLiteral("Topic"));
    QCOMPARE(tree->topLevelItem(2)->text(0), QStringLiteral("Date"));
    QCOMPARE(tree->topLevelItem(3)->text(0), QStringLiteral("Deleted"));
    // Every section carries its icon; "Deleted" starts collapsed.
    for (int i = 0; i < 4; ++i)
        QVERIFY(!tree->topLevelItem(i)->icon(0).isNull());
    QVERIFY(tree->topLevelItem(1)->isExpanded());
    QVERIFY(!tree->topLevelItem(3)->isExpanded());
    auto *todayGroup = groupItem(tree, now);
    auto *yesterdayGroup = groupItem(tree, now.addDays(-1));
    auto *oldGroup = groupItem(tree, now.addDays(-4));
    QVERIFY(todayGroup);
    QVERIFY(yesterdayGroup);
    QVERIFY(oldGroup);
    QVERIFY(todayGroup->isExpanded());
    QVERIFY(!yesterdayGroup->isExpanded());
    QVERIFY(!oldGroup->isExpanded());
    QCOMPARE(todayGroup->childCount(), 1);
    QCOMPARE(yesterdayGroup->childCount(), 1);
    QCOMPARE(oldGroup->childCount(), 1);
    QCOMPARE(todayGroup->child(0)->text(0), QStringLiteral("today chat"));
}

// Chats older than the weekday window are listed under their month: the month
// node holds one group per day, and the chats hang below their day.
void TestSidebar::dateSectionListsDaysUnderTheirMonth() {
    const QDateTime now = QDateTime::currentDateTime();
    const QDate base = now.date().addMonths(-2);
    const QDate newerDay(base.year(), base.month(), 15);
    const QDate olderDay(base.year(), base.month(), 14);
    const QDate otherMonth = now.date().addMonths(-3);
    auto newer = makeSession(QStringLiteral("newer day chat"), QDateTime(newerDay, QTime(10, 0)));
    auto older = makeSession(QStringLiteral("older day chat"), QDateTime(olderDay, QTime(9, 0)));
    auto other =
        makeSession(QStringLiteral("other month chat"), QDateTime(otherMonth, QTime(10, 0)));
    const QVector<ChatSession *> sessions{newer.get(), older.get(), other.get()};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions(sessions);

    auto *dateSection = sectionItem(tree, QStringLiteral("date"));
    QVERIFY(dateSection);
    // Every child of "Date" is a group (chats hang below a day).
    for (int i = 0; i < dateSection->childCount(); ++i)
        QVERIFY(dateSection->child(i)->data(0, kIsGroupRole).toBool());

    auto monthNode = [dateSection](const QDate &date) -> QTreeWidgetItem * {
        const QString key = QStringLiteral("month:%1-%2")
                                .arg(date.year())
                                .arg(date.month(), 2, 10, QLatin1Char('0'));
        for (int i = 0; i < dateSection->childCount(); ++i) {
            if (dateSection->child(i)->data(0, Qt::UserRole).toString() == key)
                return dateSection->child(i);
        }
        return nullptr;
    };
    auto dayLabel = [](const QDate &date) {
        return SessionGrouper::groupLabel(
            QStringLiteral("monthday:%1").arg(date.toString(Qt::ISODate)));
    };

    auto *month = monthNode(base);
    QVERIFY2(month, qPrintable(base.toString(Qt::ISODate)));
    // One day group per day, newest first, each holding its chats.
    QCOMPARE(month->childCount(), 2);
    QCOMPARE(month->child(0)->text(0), dayLabel(newerDay));
    QCOMPARE(month->child(0)->childCount(), 1);
    QCOMPARE(month->child(0)->child(0)->text(0), QStringLiteral("newer day chat"));
    QCOMPARE(month->child(1)->text(0), dayLabel(olderDay));
    QCOMPARE(month->child(1)->child(0)->text(0), QStringLiteral("older day chat"));
    // Past months and the day groups below them start collapsed; only
    // "Today" is expanded on the first build.
    QVERIFY(!month->isExpanded());
    QVERIFY(!month->child(0)->isExpanded());
    QVERIFY(!month->child(1)->isExpanded());

    // A different month gets its own node.
    auto *otherNode = monthNode(otherMonth);
    QVERIFY2(otherNode, qPrintable(otherMonth.toString(Qt::ISODate)));
    QCOMPARE(otherNode->childCount(), 1);
    QCOMPARE(otherNode->child(0)->child(0)->text(0), QStringLiteral("other month chat"));
    QCOMPARE(dateSection->indexOfChild(otherNode), 1);
    QCOMPARE(dateSection->indexOfChild(month), 0);
}

// The running month has no month node: its days are listed directly below
// "Date" until the month is over.
void TestSidebar::currentMonthDaysStayBelowDate() {
    const QDate today = QDate::currentDate();
    // The 1st of the running month is older than the weekday window as soon as
    // the month has more than six days.
    if (today.day() <= 6)
        QSKIP("the running month has no day outside the weekday window yet");
    const QDate day(today.year(), today.month(), 1);
    auto session = makeSession(QStringLiteral("current month chat"), QDateTime(day, QTime(10, 0)));
    const QVector<ChatSession *> sessions{session.get()};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions(sessions);

    auto *dateSection = sectionItem(tree, QStringLiteral("date"));
    QVERIFY(dateSection);
    QCOMPARE(dateSection->childCount(), 1);
    // No month node: the day group hangs directly below "Date".
    auto *dayGroup = dateSection->child(0);
    QVERIFY(dayGroup->data(0, kIsGroupRole).toBool());
    QVERIFY(dayGroup->data(0, Qt::UserRole).toString().startsWith(QStringLiteral("monthday:")));
    QCOMPARE(dayGroup->childCount(), 1);
    QCOMPARE(dayGroup->child(0)->text(0), QStringLiteral("current month chat"));
    QVERIFY(!dayGroup->isExpanded());
}

void TestSidebar::rebuildPreservesExpandState() {
    const QDateTime now = QDateTime::currentDateTime();
    auto today = makeSession(QStringLiteral("today chat"), now);
    auto yesterday = makeSession(QStringLiteral("yesterday chat"), now.addDays(-1));
    const QVector<ChatSession *> sessions{today.get(), yesterday.get()};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions(sessions);

    auto *todayGroup = groupItem(tree, now);
    auto *yesterdayGroup = groupItem(tree, now.addDays(-1));
    QVERIFY(todayGroup && yesterdayGroup);
    QVERIFY(todayGroup->isExpanded());
    QVERIFY(!yesterdayGroup->isExpanded());

    // The user expands Yesterday; a rebuild must keep that state.
    yesterdayGroup->setExpanded(true);
    sidebar.setSessions(sessions);

    todayGroup = groupItem(tree, now);
    yesterdayGroup = groupItem(tree, now.addDays(-1));
    QVERIFY(todayGroup && yesterdayGroup);
    QVERIFY(todayGroup->isExpanded());
    QVERIFY(yesterdayGroup->isExpanded());
}

void TestSidebar::collapsingAllGroupsStaysCollapsed() {
    const QDateTime now = QDateTime::currentDateTime();
    auto today = makeSession(QStringLiteral("today chat"), now);
    const QVector<ChatSession *> sessions{today.get()};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions(sessions);

    auto *todayGroup = groupItem(tree, now);
    QVERIFY(todayGroup);
    QVERIFY(todayGroup->isExpanded());

    // Collapsing the only group must not re-expand it on the next rebuild.
    todayGroup->setExpanded(false);
    sidebar.setSessions(sessions);

    todayGroup = groupItem(tree, now);
    QVERIFY(todayGroup);
    QVERIFY(!todayGroup->isExpanded());
}

void TestSidebar::currentSessionIdIsNullForGroupItems() {
    const QDateTime now = QDateTime::currentDateTime();
    auto today = makeSession(QStringLiteral("today chat"), now);
    const QVector<ChatSession *> sessions{today.get()};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions(sessions);

    auto *group = groupItem(tree, now);
    QVERIFY(group);
    tree->setCurrentItem(group);
    QVERIFY(sidebar.currentSessionId().isNull());

    tree->setCurrentItem(group->child(0));
    QCOMPARE(sidebar.currentSessionId(), today->id());
}

void TestSidebar::sidebarHasNoToolbarButtons() {
    // New chat / settings live in the main window toolbar now; the sidebar
    // only contains the history tree.
    Sidebar sidebar;
    QVERIFY(sidebar.findChildren<QPushButton *>().isEmpty());
    QVERIFY(sidebar.findChild<QTreeWidget *>() != nullptr);
}

void TestSidebar::emptySessionsClearTree() {
    const QDateTime now = QDateTime::currentDateTime();
    auto today = makeSession(QStringLiteral("today chat"), now);

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions({today.get()});
    // The sections stay, the chat is listed under "Date".
    QCOMPARE(tree->topLevelItemCount(), 4);
    QCOMPARE(countChatItems(tree), 1);

    sidebar.setSessions({});
    QCOMPARE(tree->topLevelItemCount(), 4);
    QCOMPARE(countChatItems(tree), 0);
}

// The running/unread badges: a running chat shows a spinner icon, an
// unread chat a dot; a chat that is neither has no icon. Rebuilding the
// tree (setSessions) must keep the badges.
void TestSidebar::indicatorsBadgeRunningAndUnreadChats() {
    const QDateTime now = QDateTime::currentDateTime();
    auto running = makeSession(QStringLiteral("running chat"), now);
    auto unread = makeSession(QStringLiteral("unread chat"), now);
    auto plain = makeSession(QStringLiteral("plain chat"), now);
    const QVector<ChatSession *> sessions{running.get(), unread.get(), plain.get()};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions(sessions);

    sidebar.setIndicators({running->id()}, {unread->id()}, {});

    auto *group = groupItem(tree, now);
    QVERIFY(group);
    QCOMPARE(group->childCount(), 3);
    bool sawRunning = false;
    bool sawUnread = false;
    bool sawPlain = false;
    for (int i = 0; i < group->childCount(); ++i) {
        auto *item = group->child(i);
        const QUuid id(item->data(0, Qt::UserRole).toString());
        if (id == running->id()) {
            QVERIFY(!item->icon(0).isNull());
            QVERIFY(item->toolTip(0).contains(QStringLiteral("generating")));
            sawRunning = true;
        } else if (id == unread->id()) {
            QVERIFY(!item->icon(0).isNull());
            QVERIFY(item->toolTip(0).contains(QStringLiteral("unread")));
            sawUnread = true;
        } else {
            QVERIFY(item->icon(0).isNull());
            QCOMPARE(item->toolTip(0), item->text(0));
            sawPlain = true;
        }
    }
    QVERIFY(sawRunning && sawUnread && sawPlain);

    // A rebuild must keep the badges.
    sidebar.setSessions(sessions);
    group = groupItem(tree, now);
    QVERIFY(group);
    bool runningKept = false;
    bool unreadKept = false;
    for (int i = 0; i < group->childCount(); ++i) {
        auto *item = group->child(i);
        const QUuid id(item->data(0, Qt::UserRole).toString());
        if (id == running->id() && !item->icon(0).isNull())
            runningKept = true;
        if (id == unread->id() && !item->icon(0).isNull())
            unreadKept = true;
    }
    QVERIFY(runningKept);
    QVERIFY(unreadKept);

    // Clearing the indicators removes the badges again.
    sidebar.setIndicators({}, {}, {});
    group = groupItem(tree, now);
    QVERIFY(group);
    for (int i = 0; i < group->childCount(); ++i)
        QVERIFY(group->child(i)->icon(0).isNull());
}

// The draft badge: a chat with an unsent composer draft shows the
// edit-entry icon and an "unsent draft" tooltip; running/unread win over
// the draft icon when several states apply at once.
void TestSidebar::indicatorsBadgeDraftChats() {
    const QDateTime now = QDateTime::currentDateTime();
    auto draft = makeSession(QStringLiteral("draft chat"), now);
    auto runningDraft = makeSession(QStringLiteral("running draft chat"), now);
    auto plain = makeSession(QStringLiteral("plain chat"), now);
    const QVector<ChatSession *> sessions{draft.get(), runningDraft.get(), plain.get()};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions(sessions);

    sidebar.setIndicators({runningDraft->id()}, {}, {draft->id(), runningDraft->id()});

    auto *group = groupItem(tree, now);
    QVERIFY(group);
    QCOMPARE(group->childCount(), 3);
    bool sawDraft = false;
    bool sawRunningDraft = false;
    bool sawPlain = false;
    for (int i = 0; i < group->childCount(); ++i) {
        auto *item = group->child(i);
        const QUuid id(item->data(0, Qt::UserRole).toString());
        if (id == draft->id()) {
            QVERIFY(!item->icon(0).isNull());
            QVERIFY(item->toolTip(0).contains(QStringLiteral("unsent draft")));
            sawDraft = true;
        } else if (id == runningDraft->id()) {
            // Running has priority over the draft badge.
            QVERIFY(!item->icon(0).isNull());
            QVERIFY(item->toolTip(0).contains(QStringLiteral("generating")));
            QVERIFY(item->toolTip(0).contains(QStringLiteral("unsent draft")));
            sawRunningDraft = true;
        } else {
            QVERIFY(item->icon(0).isNull());
            QCOMPARE(item->toolTip(0), item->text(0));
            sawPlain = true;
        }
    }
    QVERIFY(sawDraft && sawRunningDraft && sawPlain);

    // Clearing the draft set removes the badge again.
    sidebar.setIndicators({}, {}, {});
    group = groupItem(tree, now);
    QVERIFY(group);
    for (int i = 0; i < group->childCount(); ++i)
        QVERIFY(group->child(i)->icon(0).isNull());
}

// The three top-level sections: pinned chats appear under "Pinned" (sorted
// by last activity, newest first) and NOT in the date groups; deleted chats
// appear under "Deleted" (sorted by deletion time, newest first) and not in
// the date groups either. Section headers carry their icons.
void TestSidebar::pinnedAndDeletedSections() {
    const QDateTime now = QDateTime::currentDateTime();
    auto pinnedOld = makeSession(QStringLiteral("pinned old"), now.addSecs(-7200));
    auto pinnedNew = makeSession(QStringLiteral("pinned new"), now);
    pinnedOld->setPinned(true);
    pinnedNew->setPinned(true);
    auto deletedOld = makeSession(QStringLiteral("deleted old"), now.addDays(-5));
    auto deletedNew = makeSession(QStringLiteral("deleted new"), now.addDays(-1));
    deletedOld->setDeletedAt(now.addDays(-10));
    deletedNew->setDeletedAt(now.addDays(-2));
    auto normal = makeSession(QStringLiteral("normal chat"), now);
    const QVector<ChatSession *> sessions{pinnedOld.get(), pinnedNew.get(), deletedOld.get(),
                                          deletedNew.get(), normal.get()};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions(sessions);

    auto *pinnedSection = sectionItem(tree, QStringLiteral("pinned"));
    auto *dateSection = sectionItem(tree, QStringLiteral("date"));
    auto *deletedSection = sectionItem(tree, QStringLiteral("deleted"));
    QVERIFY(pinnedSection && dateSection && deletedSection);
    QVERIFY(!pinnedSection->icon(0).isNull());
    QVERIFY(!dateSection->icon(0).isNull());
    QVERIFY(!deletedSection->icon(0).isNull());

    // Pinned: newest activity first, and only pinned chats.
    QCOMPARE(pinnedSection->childCount(), 2);
    QCOMPARE(pinnedSection->child(0)->text(0), QStringLiteral("pinned new"));
    QCOMPARE(pinnedSection->child(1)->text(0), QStringLiteral("pinned old"));

    // Deleted: newest deletion first.
    QCOMPARE(deletedSection->childCount(), 2);
    QCOMPARE(deletedSection->child(0)->text(0), QStringLiteral("deleted new"));
    QCOMPARE(deletedSection->child(1)->text(0), QStringLiteral("deleted old"));

    // Only the normal chat is in the date-based groups.
    auto *todayGroup = groupItem(tree, now);
    QVERIFY(todayGroup);
    QCOMPARE(todayGroup->childCount(), 1);
    QCOMPARE(todayGroup->child(0)->text(0), QStringLiteral("normal chat"));
    QCOMPARE(countChatItems(tree), 5);
}

// The "Topic" section lists one item per topic (with the folder icon);
// chats assigned to a topic appear under that topic only — not in the date
// groups and not under "Pinned".
void TestSidebar::topicsSectionListsChatsUnderTheirTopic() {
    const QDateTime now = QDateTime::currentDateTime();
    auto inTopic = makeSession(QStringLiteral("topic chat"), now);
    inTopic->setTopicId(QStringLiteral("t1"));
    auto pinned = makeSession(QStringLiteral("pinned chat"), now);
    pinned->setPinned(true);
    auto plain = makeSession(QStringLiteral("plain chat"), now);
    const QVector<ChatSession *> sessions{inTopic.get(), pinned.get(), plain.get()};
    const QVector<StoredTopic> topics{
        StoredTopic{.id = QStringLiteral("t1"), .name = QStringLiteral("Research")},
        StoredTopic{.id = QStringLiteral("t2"), .name = QStringLiteral("Work")}};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions(sessions);
    sidebar.setTopics(topics);

    auto *topicsSection = sectionItem(tree, QStringLiteral("topics"));
    QVERIFY(topicsSection);
    QVERIFY(!topicsSection->icon(0).isNull());
    QCOMPARE(topicsSection->childCount(), 2);
    auto *t1 = topicItem(tree, QStringLiteral("t1"));
    auto *t2 = topicItem(tree, QStringLiteral("t2"));
    QVERIFY(t1 && t2);
    QCOMPARE(t1->text(0), QStringLiteral("Research"));
    QCOMPARE(t2->text(0), QStringLiteral("Work"));
    QVERIFY(!t1->icon(0).isNull());
    QCOMPARE(t1->childCount(), 1);
    QCOMPARE(t1->child(0)->text(0), QStringLiteral("topic chat"));
    QCOMPARE(t1->child(0)->data(0, kTopicIdRole).toString(), QStringLiteral("t1"));
    QCOMPARE(t2->childCount(), 0);

    // The topic chat is neither in the date groups nor under "Pinned".
    auto *todayGroup = groupItem(tree, now);
    QVERIFY(todayGroup);
    QCOMPARE(todayGroup->childCount(), 1);
    QCOMPARE(todayGroup->child(0)->text(0), QStringLiteral("plain chat"));
    auto *pinnedSection = sectionItem(tree, QStringLiteral("pinned"));
    QVERIFY(pinnedSection);
    QCOMPARE(pinnedSection->childCount(), 1);
    QCOMPARE(pinnedSection->child(0)->text(0), QStringLiteral("pinned chat"));
    QCOMPARE(countChatItems(tree), 3);
}

// "Deleted" starts collapsed on the first build, and a rebuild after a chat
// was deleted does not expand it either (only the user can).
void TestSidebar::deletedSectionNotExpandedOnFirstBuildOrAfterDelete() {
    const QDateTime now = QDateTime::currentDateTime();
    auto plain = makeSession(QStringLiteral("plain chat"), now);
    const QVector<ChatSession *> sessions{plain.get()};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions(sessions);
    auto *deletedSection = sectionItem(tree, QStringLiteral("deleted"));
    QVERIFY(deletedSection);
    QVERIFY(!deletedSection->isExpanded());

    // Soft-delete the chat: the rebuild must not expand "Deleted".
    plain->setDeletedAt(now);
    sidebar.setSessions(sessions);
    deletedSection = sectionItem(tree, QStringLiteral("deleted"));
    QVERIFY(deletedSection);
    QVERIFY(!deletedSection->isExpanded());
    QCOMPARE(deletedSection->childCount(), 1);

    // Expanding it manually is preserved across rebuilds.
    deletedSection->setExpanded(true);
    sidebar.setSessions(sessions);
    deletedSection = sectionItem(tree, QStringLiteral("deleted"));
    QVERIFY(deletedSection->isExpanded());
}

// Right-clicking the "Topic" section header offers "New topic".
void TestSidebar::contextMenuTopicHeaderCreatesTopic() {
    Sidebar sidebar;
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions({});
    sidebar.setTopics(
        {StoredTopic{.id = QStringLiteral("t1"), .name = QStringLiteral("Research")}});

    auto *topicsSection = sectionItem(tree, QStringLiteral("topics"));
    QVERIFY(topicsSection);
    QSignalSpy spy(&sidebar, &Sidebar::topicCreateRequested);
    QVERIFY(triggerContextMenuAction(&sidebar, tree, topicsSection, {QStringLiteral("New topic")}));
    QCOMPARE(spy.count(), 1);
}

// Right-clicking a topic offers "New topic", "Rename topic" and
// "Delete topic"; rename/delete carry the topic id.
void TestSidebar::contextMenuTopicItemRenamesAndDeletes() {
    Sidebar sidebar;
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions({});
    sidebar.setTopics(
        {StoredTopic{.id = QStringLiteral("t1"), .name = QStringLiteral("Research")}});

    auto *t1 = topicItem(tree, QStringLiteral("t1"));
    QVERIFY(t1);

    QSignalSpy renameSpy(&sidebar, &Sidebar::topicRenameRequested);
    QVERIFY(triggerContextMenuAction(&sidebar, tree, t1, {QStringLiteral("Rename topic")}));
    QCOMPARE(renameSpy.count(), 1);
    QCOMPARE(renameSpy.takeFirst().at(0).toString(), QStringLiteral("t1"));

    QSignalSpy deleteSpy(&sidebar, &Sidebar::topicDeleteRequested);
    QVERIFY(triggerContextMenuAction(&sidebar, tree, t1, {QStringLiteral("Delete topic")}));
    QCOMPARE(deleteSpy.count(), 1);
    QCOMPARE(deleteSpy.takeFirst().at(0).toString(), QStringLiteral("t1"));

    QSignalSpy createSpy(&sidebar, &Sidebar::topicCreateRequested);
    QVERIFY(triggerContextMenuAction(&sidebar, tree, t1, {QStringLiteral("New topic")}));
    QCOMPARE(createSpy.count(), 1);
}

void TestSidebar::contextMenuTopicItemStartsNewChat() {
    Sidebar sidebar;
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions({});
    sidebar.setTopics(
        {StoredTopic{.id = QStringLiteral("t1"), .name = QStringLiteral("Research")}});
    auto *topic = topicItem(tree, QStringLiteral("t1"));
    QVERIFY(topic);

    QSignalSpy spy(&sidebar, &Sidebar::topicNewChatRequested);
    QVERIFY(triggerContextMenuAction(&sidebar, tree, topic, {QStringLiteral("New Chat")}));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.takeFirst().at(0).toString(), QStringLiteral("t1"));
}

// A chat inside a topic gets "Pin chat", "Rename", "Move to topic"
// (submenu), "Remove from topic" and "Delete chat".
void TestSidebar::contextMenuChatInTopic() {
    const QDateTime now = QDateTime::currentDateTime();
    auto chat = makeSession(QStringLiteral("topic chat"), now);
    chat->setTopicId(QStringLiteral("t1"));

    Sidebar sidebar;
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions({chat.get()});
    sidebar.setTopics({StoredTopic{.id = QStringLiteral("t1"), .name = QStringLiteral("Research")},
                       StoredTopic{.id = QStringLiteral("t2"), .name = QStringLiteral("Work")}});
    auto *t1 = topicItem(tree, QStringLiteral("t1"));
    QVERIFY(t1);
    t1->setExpanded(true);
    auto *item = chatItem(tree, chat->id());
    QVERIFY(item);

    QSignalSpy pinSpy(&sidebar, &Sidebar::sessionPinToggled);
    QVERIFY(triggerContextMenuAction(&sidebar, tree, item, {QStringLiteral("Pin chat")}));
    QCOMPARE(pinSpy.count(), 1);
    QCOMPARE(pinSpy.takeFirst().at(0).value<QUuid>(), chat->id());

    QSignalSpy renameSpy(&sidebar, &Sidebar::sessionRenameRequested);
    QVERIFY(triggerContextMenuAction(&sidebar, tree, item, {QStringLiteral("Rename")}));
    QCOMPARE(renameSpy.count(), 1);
    QCOMPARE(renameSpy.takeFirst().at(0).value<QUuid>(), chat->id());

    QSignalSpy moveSpy(&sidebar, &Sidebar::sessionMoveToTopicRequested);
    QVERIFY(triggerContextMenuAction(&sidebar, tree, item,
                                     {QStringLiteral("Move to topic"), QStringLiteral("Work")}));
    QCOMPARE(moveSpy.count(), 1);
    const auto moveArgs = moveSpy.takeFirst();
    QCOMPARE(moveArgs.at(0).value<QUuid>(), chat->id());
    QCOMPARE(moveArgs.at(1).toString(), QStringLiteral("t2"));

    QSignalSpy removeSpy(&sidebar, &Sidebar::sessionRemoveFromTopicRequested);
    QVERIFY(triggerContextMenuAction(&sidebar, tree, item, {QStringLiteral("Remove from topic")}));
    QCOMPARE(removeSpy.count(), 1);
    QCOMPARE(removeSpy.takeFirst().at(0).value<QUuid>(), chat->id());

    QSignalSpy deleteSpy(&sidebar, &Sidebar::sessionDeleteRequested);
    QVERIFY(triggerContextMenuAction(&sidebar, tree, item, {QStringLiteral("Delete chat")}));
    QCOMPARE(deleteSpy.count(), 1);
    QVERIFY(deleteSpy.takeFirst().at(0).value<QList<QUuid>>().contains(chat->id()));
}

// Chats under "Date"/"Pinned" get "Rename" and "Move to topic" as well (plus
// Pin/Unpin and Delete) — but no "Remove from topic".
void TestSidebar::contextMenuChatInDateAndPinnedHasRenameAndMoveToTopic() {
    const QDateTime now = QDateTime::currentDateTime();
    auto dated = makeSession(QStringLiteral("date chat"), now);
    auto pinned = makeSession(QStringLiteral("pinned chat"), now);
    pinned->setPinned(true);

    Sidebar sidebar;
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions({dated.get(), pinned.get()});
    sidebar.setTopics(
        {StoredTopic{.id = QStringLiteral("t1"), .name = QStringLiteral("Research")}});

    auto *dateItem = chatItem(tree, dated->id());
    QVERIFY(dateItem);
    QVERIFY(contextMenuAction(&sidebar, tree, dateItem, {QStringLiteral("Rename")}));
    QVERIFY(contextMenuAction(&sidebar, tree, dateItem,
                              {QStringLiteral("Move to topic"), QStringLiteral("Research")}));
    QVERIFY(contextMenuAction(&sidebar, tree, dateItem, {QStringLiteral("Pin chat")}));
    QVERIFY(!contextMenuAction(&sidebar, tree, dateItem, {QStringLiteral("Remove from topic")}));

    QSignalSpy moveSpy(&sidebar, &Sidebar::sessionMoveToTopicRequested);
    QVERIFY(triggerContextMenuAction(
        &sidebar, tree, dateItem, {QStringLiteral("Move to topic"), QStringLiteral("Research")}));
    QCOMPARE(moveSpy.count(), 1);
    QCOMPARE(moveSpy.takeFirst().at(1).toString(), QStringLiteral("t1"));

    auto *pinnedItem = chatItem(tree, pinned->id());
    QVERIFY(pinnedItem);
    QVERIFY(contextMenuAction(&sidebar, tree, pinnedItem, {QStringLiteral("Unpin chat")}));
    QVERIFY(contextMenuAction(&sidebar, tree, pinnedItem, {QStringLiteral("Rename")}));
    QVERIFY(contextMenuAction(&sidebar, tree, pinnedItem,
                              {QStringLiteral("Move to topic"), QStringLiteral("Research")}));
}

// Chats under "Deleted" get "Rename" and "Move to topic" in addition to
// "Restore" and "Permanently delete".
void TestSidebar::contextMenuChatInDeleted() {
    const QDateTime now = QDateTime::currentDateTime();
    auto chat = makeSession(QStringLiteral("deleted chat"), now);
    chat->setDeletedAt(now);

    Sidebar sidebar;
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions({chat.get()});
    sidebar.setTopics(
        {StoredTopic{.id = QStringLiteral("t1"), .name = QStringLiteral("Research")}});
    auto *deletedSection = sectionItem(tree, QStringLiteral("deleted"));
    QVERIFY(deletedSection);
    deletedSection->setExpanded(true);
    auto *item = chatItem(tree, chat->id());
    QVERIFY(item);

    QSignalSpy renameSpy(&sidebar, &Sidebar::sessionRenameRequested);
    QVERIFY(triggerContextMenuAction(&sidebar, tree, item, {QStringLiteral("Rename")}));
    QCOMPARE(renameSpy.count(), 1);

    QSignalSpy moveSpy(&sidebar, &Sidebar::sessionMoveToTopicRequested);
    QVERIFY(triggerContextMenuAction(
        &sidebar, tree, item, {QStringLiteral("Move to topic"), QStringLiteral("Research")}));
    QCOMPARE(moveSpy.count(), 1);
    QCOMPARE(moveSpy.takeFirst().at(1).toString(), QStringLiteral("t1"));

    QSignalSpy restoreSpy(&sidebar, &Sidebar::sessionRestoreRequested);
    QVERIFY(triggerContextMenuAction(&sidebar, tree, item, {QStringLiteral("Restore")}));
    QCOMPARE(restoreSpy.count(), 1);
    QVERIFY(restoreSpy.takeFirst().at(0).value<QList<QUuid>>().contains(chat->id()));

    QSignalSpy permSpy(&sidebar, &Sidebar::sessionPermanentDeleteRequested);
    QVERIFY(triggerContextMenuAction(&sidebar, tree, item, {QStringLiteral("Permanently delete")}));
    QCOMPARE(permSpy.count(), 1);
    QVERIFY(permSpy.takeFirst().at(0).value<QList<QUuid>>().contains(chat->id()));
}

// The "Move to topic" submenu lists all topics; the topic the chat is
// already in is disabled.
void TestSidebar::moveToTopicSubmenuListsTopicsAndDisablesCurrent() {
    const QDateTime now = QDateTime::currentDateTime();
    auto chat = makeSession(QStringLiteral("topic chat"), now);
    chat->setTopicId(QStringLiteral("t1"));

    Sidebar sidebar;
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions({chat.get()});
    sidebar.setTopics({StoredTopic{.id = QStringLiteral("t1"), .name = QStringLiteral("Research")},
                       StoredTopic{.id = QStringLiteral("t2"), .name = QStringLiteral("Work")}});
    auto *t1 = topicItem(tree, QStringLiteral("t1"));
    QVERIFY(t1);
    t1->setExpanded(true);
    auto *item = chatItem(tree, chat->id());
    QVERIFY(item);

    bool currentEnabled = true;
    QVERIFY(contextMenuAction(&sidebar, tree, item,
                              {QStringLiteral("Move to topic"), QStringLiteral("Research")},
                              &currentEnabled));
    QVERIFY(!currentEnabled); // the chat's current topic is disabled
    bool otherEnabled = false;
    QVERIFY(contextMenuAction(&sidebar, tree, item,
                              {QStringLiteral("Move to topic"), QStringLiteral("Work")},
                              &otherEnabled));
    QVERIFY(otherEnabled);
}

// Drag&drop: dropping a chat onto a topic/section emits sessionsDropped with
// the target section (and topic id for topic items).
void TestSidebar::dropChatOntoSectionsAndTopics() {
    const QDateTime now = QDateTime::currentDateTime();
    auto chat = makeSession(QStringLiteral("chat"), now);
    const QVector<ChatSession *> sessions{chat.get()};

    Sidebar sidebar;
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions(sessions);
    sidebar.setTopics(
        {StoredTopic{.id = QStringLiteral("t1"), .name = QStringLiteral("Research")}});
    auto *item = chatItem(tree, chat->id());
    QVERIFY(item);
    auto *t1 = topicItem(tree, QStringLiteral("t1"));
    QVERIFY(t1);
    t1->setExpanded(true);

    QSignalSpy spy(&sidebar, &Sidebar::sessionsDropped);

    dropOn(sidebar, tree, item, t1);
    QCOMPARE(spy.count(), 1);
    auto args = spy.takeFirst();
    QCOMPARE(args.at(0).value<QList<QUuid>>(), QList<QUuid>{chat->id()});
    QCOMPARE(args.at(1).toString(), QStringLiteral("topics"));
    QCOMPARE(args.at(2).toString(), QStringLiteral("t1"));

    dropOn(sidebar, tree, item, sectionItem(tree, QStringLiteral("pinned")));
    QCOMPARE(spy.count(), 1);
    args = spy.takeFirst();
    QCOMPARE(args.at(0).value<QList<QUuid>>(), QList<QUuid>{chat->id()});
    QCOMPARE(args.at(1).toString(), QStringLiteral("pinned"));
    QVERIFY(args.at(2).toString().isEmpty());

    dropOn(sidebar, tree, item, groupItem(tree, now));
    QCOMPARE(spy.count(), 1);
    args = spy.takeFirst();
    QCOMPARE(args.at(1).toString(), QStringLiteral("date"));

    dropOn(sidebar, tree, item, sectionItem(tree, QStringLiteral("topics")));
    QCOMPARE(spy.count(), 1);
    args = spy.takeFirst();
    QCOMPARE(args.at(1).toString(), QStringLiteral("topics"));
    QVERIFY(args.at(2).toString().isEmpty()); // the "Topic" header: leave topic

    dropOn(sidebar, tree, item, sectionItem(tree, QStringLiteral("deleted")));
    QCOMPARE(spy.count(), 1);
    args = spy.takeFirst();
    QCOMPARE(args.at(1).toString(), QStringLiteral("deleted"));
}

// Chats in the "Deleted" section are not offered for another (soft) delete.
void TestSidebar::deletableSelectionExcludesDeletedChats() {
    const QDateTime now = QDateTime::currentDateTime();
    auto deleted = makeSession(QStringLiteral("deleted chat"), now);
    deleted->setDeletedAt(now.addDays(-1));
    auto plain = makeSession(QStringLiteral("plain chat"), now);
    const QVector<ChatSession *> sessions{deleted.get(), plain.get()};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions(sessions);

    tree->selectAll();
    const QList<QUuid> deletable = sidebar.deletableSelectedSessionIds();
    QCOMPARE(deletable.size(), 1);
    QCOMPARE(deletable.first(), plain->id());
}

// Ctrl+click adds to the selection, Shift+click selects a range, and a
// group header can be added with Ctrl+click as well.
void TestSidebar::multiSelectionViaCtrlAndShiftClick() {
    const QDateTime now = QDateTime::currentDateTime();
    auto s0 = makeSession(QStringLiteral("chat 0"), now);
    auto s1 = makeSession(QStringLiteral("chat 1"), now);
    auto s2 = makeSession(QStringLiteral("chat 2"), now);
    const QVector<ChatSession *> sessions{s0.get(), s1.get(), s2.get()};

    Sidebar sidebar;
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    QCOMPARE(tree->selectionMode(), QAbstractItemView::ExtendedSelection);
    sidebar.setSessions(sessions);

    auto *group = groupItem(tree, now);
    QVERIFY(group);
    QCOMPARE(group->childCount(), 3);
    auto *i0 = group->child(0);
    auto *i1 = group->child(1);
    auto *i2 = group->child(2);

    // Plain click selects only the clicked chat.
    QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                      tree->visualItemRect(i0).center());
    QCOMPARE(tree->selectedItems().size(), 1);

    // Shift+click selects the whole range from the anchor to the clicked item.
    QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::ShiftModifier,
                      tree->visualItemRect(i2).center());
    QCOMPARE(tree->selectedItems().size(), 3);

    // Ctrl+click toggles a single item off again.
    QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::ControlModifier,
                      tree->visualItemRect(i1).center());
    QCOMPARE(tree->selectedItems().size(), 2);

    // Ctrl+click on the group header adds all of its chats to the selection.
    QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::ControlModifier,
                      tree->visualItemRect(group).center());
    QVERIFY(group->isSelected());
    QCOMPARE(sidebar.selectedSessionIds().size(), 3);
}

// Selecting a top-level group item yields all chats of that group.
void TestSidebar::selectedGroupExpandsToItsChats() {
    const QDateTime now = QDateTime::currentDateTime();
    auto t0 = makeSession(QStringLiteral("today 0"), now);
    auto t1 = makeSession(QStringLiteral("today 1"), now);
    auto y0 = makeSession(QStringLiteral("yesterday 0"), now.addDays(-1));
    const QVector<ChatSession *> sessions{t0.get(), t1.get(), y0.get()};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions(sessions);

    auto *todayGroup = groupItem(tree, now);
    QVERIFY(todayGroup);
    todayGroup->setSelected(true);

    const QList<QUuid> ids = sidebar.selectedSessionIds();
    QCOMPARE(ids.size(), 2);
    QVERIFY(ids.contains(t0->id()));
    QVERIFY(ids.contains(t1->id()));
    QVERIFY(!ids.contains(y0->id()));
}

// Only chats that are neither running nor unread may be deleted.
void TestSidebar::deletableSelectionExcludesRunningAndUnread() {
    const QDateTime now = QDateTime::currentDateTime();
    auto running = makeSession(QStringLiteral("running chat"), now);
    auto unread = makeSession(QStringLiteral("unread chat"), now);
    auto plain = makeSession(QStringLiteral("plain chat"), now);
    const QVector<ChatSession *> sessions{running.get(), unread.get(), plain.get()};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions(sessions);
    sidebar.setIndicators({running->id()}, {unread->id()}, {});

    tree->selectAll();
    QCOMPARE(sidebar.selectedSessionIds().size(), 3);
    const QList<QUuid> deletable = sidebar.deletableSelectedSessionIds();
    QCOMPARE(deletable.size(), 1);
    QCOMPARE(deletable.first(), plain->id());

    // Selecting only the running chat leaves nothing deletable.
    tree->clearSelection();
    auto *group = groupItem(tree, now);
    QVERIFY(group);
    for (int i = 0; i < group->childCount(); ++i) {
        auto *item = group->child(i);
        if (QUuid(item->data(0, Qt::UserRole).toString()) == running->id())
            item->setSelected(true);
    }
    QVERIFY(sidebar.deletableSelectedSessionIds().isEmpty());
}

// The Delete key emits the deletable selected chats (running/unread are
// filtered out).
// NOLINTBEGIN(clang-analyzer-cplusplus.NewDelete): Qt 6.8.2 QPointer false positive
void TestSidebar::deleteKeyEmitsDeletableSelection() {
    const QDateTime now = QDateTime::currentDateTime();
    auto running = makeSession(QStringLiteral("running chat"), now);
    auto plain0 = makeSession(QStringLiteral("plain 0"), now);
    auto plain1 = makeSession(QStringLiteral("plain 1"), now);
    const QVector<ChatSession *> sessions{running.get(), plain0.get(), plain1.get()};

    Sidebar sidebar;
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions(sessions);
    sidebar.setIndicators({running->id()}, {}, {});

    tree->selectAll();
    tree->setFocus();
    QVERIFY(QApplication::focusWidget() == tree);

    QSignalSpy spy(&sidebar, &Sidebar::sessionDeleteRequested);
    QTest::keyClick(tree, Qt::Key_Delete);
    QCOMPARE(spy.count(), 1);
    const auto ids = spy.takeFirst().at(0).value<QList<QUuid>>();
    QCOMPARE(ids.size(), 2);
    QVERIFY(!ids.contains(running->id()));
    QVERIFY(ids.contains(plain0->id()));
    QVERIFY(ids.contains(plain1->id()));
}
// NOLINTEND(clang-analyzer-cplusplus.NewDelete)

// Regression: switching the chat programmatically (e.g. via the Ctrl+Tab
// chat-cycling shortcuts) must leave exactly one selected item, even after
// a multi-selection — with ExtendedSelection setCurrentItem() alone does
// not clear the previous selection.
void TestSidebar::selectSessionClearsMultiSelection() {
    const QDateTime now = QDateTime::currentDateTime();
    auto s0 = makeSession(QStringLiteral("chat 0"), now);
    auto s1 = makeSession(QStringLiteral("chat 1"), now);
    auto s2 = makeSession(QStringLiteral("chat 2"), now);
    const QVector<ChatSession *> sessions{s0.get(), s1.get(), s2.get()};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions(sessions);

    tree->selectAll();
    // 3 chats plus the section headers (Pinned, Date, Topic, Deleted) and
    // the time group below "Date".
    QCOMPARE(tree->selectedItems().size(), 8);

    sidebar.selectSession(s1->id());
    QCOMPARE(tree->selectedItems().size(), 1);
    QCOMPARE(sidebar.currentSessionId(), s1->id());
}

void TestSidebar::topicSelectionIsExclusiveAndSurvivesRebuildsAndSearch() {
    const QDateTime now = QDateTime::currentDateTime();
    auto chat = makeSession(QStringLiteral("topic chat"), now);
    chat->setTopicId(QStringLiteral("t1"));
    const QVector<ChatSession *> sessions{chat.get()};
    const QVector<StoredTopic> topics{
        StoredTopic{.id = QStringLiteral("t1"), .name = QStringLiteral("Research")},
        StoredTopic{.id = QStringLiteral("t2"), .name = QStringLiteral("Work")}};
    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    auto *searchBox = sidebar.findChild<QLineEdit *>(QStringLiteral("searchBox"));
    QVERIFY(tree);
    QVERIFY(searchBox);
    sidebar.setSessions(sessions);
    sidebar.setTopics(topics);
    QSignalSpy topicSpy(&sidebar, &Sidebar::topicSelected);
    QSignalSpy sessionSpy(&sidebar, &Sidebar::sessionSelected);

    emit tree->itemClicked(topicItem(tree, QStringLiteral("t1")), 0);
    QCOMPARE(topicSpy.count(), 1);
    QCOMPARE(topicSpy.takeFirst().at(0).toString(), QStringLiteral("t1"));
    QCOMPARE(sidebar.currentTopicId(), QStringLiteral("t1"));
    QVERIFY(sidebar.currentSessionId().isNull());

    sidebar.setSessions(sessions);
    QCOMPARE(sidebar.currentTopicId(), QStringLiteral("t1"));
    QCOMPARE(tree->currentItem(), topicItem(tree, QStringLiteral("t1")));

    sidebar.selectSession(chat->id());
    QVERIFY(sidebar.currentTopicId().isEmpty());
    QCOMPARE(sidebar.currentSessionId(), chat->id());
    emit tree->itemClicked(chatItem(tree, chat->id()), 0);
    QCOMPARE(sessionSpy.count(), 1);
    QVERIFY(sidebar.currentTopicId().isEmpty());

    emit tree->itemClicked(topicItem(tree, QStringLiteral("t1")), 0);
    searchBox->setText(QStringLiteral("no-match"));
    sidebar.setSearchResults({});
    QVERIFY(!topicItem(tree, QStringLiteral("t1")));
    QCOMPARE(sidebar.currentTopicId(), QStringLiteral("t1"));
    searchBox->setText(QString());
    QCOMPARE(sidebar.currentTopicId(), QStringLiteral("t1"));
    QCOMPARE(tree->currentItem(), topicItem(tree, QStringLiteral("t1")));

    sidebar.setTopics({StoredTopic{.id = QStringLiteral("t2"), .name = QStringLiteral("Work")}});
    QVERIFY(sidebar.currentTopicId().isEmpty());
}

void TestSidebar::topicsHeaderClickOpensOverviewAndSurvivesRebuilds() {
    auto chat = makeSession(QStringLiteral("topic chat"), QDateTime::currentDateTime());
    chat->setTopicId(QStringLiteral("t1"));
    const QVector<ChatSession *> sessions{chat.get()};
    const QVector<StoredTopic> topics{
        StoredTopic{.id = QStringLiteral("t1"), .name = QStringLiteral("Research")}};
    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    QVERIFY(tree);
    sidebar.setSessions(sessions);
    sidebar.setTopics(topics);
    QSignalSpy overviewSpy(&sidebar, &Sidebar::topicsOverviewRequested);
    QSignalSpy topicSpy(&sidebar, &Sidebar::topicSelected);

    emit tree->itemClicked(sectionItem(tree, QStringLiteral("topics")), 0);
    QCOMPARE(overviewSpy.count(), 1);
    QCOMPARE(topicSpy.count(), 0);
    QVERIFY(sidebar.topicsOverviewSelected());
    QVERIFY(sidebar.currentTopicId().isEmpty());
    QVERIFY(sidebar.currentSessionId().isNull());

    sidebar.setTopics(topics);
    QVERIFY(sidebar.topicsOverviewSelected());
    QCOMPARE(tree->currentItem(), sectionItem(tree, QStringLiteral("topics")));

    emit tree->itemClicked(topicItem(tree, QStringLiteral("t1")), 0);
    QVERIFY(!sidebar.topicsOverviewSelected());
    QCOMPARE(topicSpy.count(), 1);
    emit tree->itemClicked(sectionItem(tree, QStringLiteral("topics")), 0);
    QCOMPARE(overviewSpy.count(), 2);
    QVERIFY(sidebar.topicsOverviewSelected());
    sidebar.selectSession(chat->id());
    QVERIFY(!sidebar.topicsOverviewSelected());
}

// While a search is active, only the matching chats stay visible, the
// groups containing hits are expanded and sections without hits disappear.
void TestSidebar::searchFiltersTreeExpandsHitsAndHidesRest() {
    const QDateTime now = QDateTime::currentDateTime();
    auto hit = makeSession(QStringLiteral("kubernetes deploy"), now);
    auto other = makeSession(QStringLiteral("cooking pasta"), now.addDays(-1));
    const QVector<ChatSession *> sessions{hit.get(), other.get()};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    auto *searchBox = sidebar.findChild<QLineEdit *>(QStringLiteral("searchBox"));
    QVERIFY(tree);
    QVERIFY(searchBox);
    sidebar.setSessions(sessions);
    QCOMPARE(countChatItems(tree), 2);

    QSignalSpy spy(&sidebar, &Sidebar::searchTextChanged);
    searchBox->setText(QStringLiteral("kubernetes"));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.takeFirst().at(0).toString(), QStringLiteral("kubernetes"));
    QCOMPARE(sidebar.searchQuery(), QStringLiteral("kubernetes"));
    sidebar.setSearchResults({hit->id()});

    QCOMPARE(countChatItems(tree), 1);
    QVERIFY(chatItem(tree, hit->id()));
    QVERIFY(!chatItem(tree, other->id()));
    // The "Date" section and the time group with the hit are expanded.
    auto *date = sectionItem(tree, QStringLiteral("date"));
    QVERIFY(date);
    QVERIFY(date->isExpanded());
    auto *today = groupItem(tree, now);
    QVERIFY(today);
    QVERIFY(today->isExpanded());
    // Sections without any hit are hidden entirely.
    QVERIFY(!sectionItem(tree, QStringLiteral("pinned")));
    QVERIFY(!sectionItem(tree, QStringLiteral("topics")));
    QVERIFY(!sectionItem(tree, QStringLiteral("deleted")));
}

// A match in the chat title is highlighted in the item text (rich text).
void TestSidebar::searchHighlightRendersWithoutRawMarkup() {
    const QDateTime now = QDateTime::currentDateTime();
    // A one-character title keeps the test font-independent: the rendered
    // highlight is a single glyph, while the raw markup string (the whole
    // <span style="...">...</span> tag) is dozens of characters — painting
    // both would be unmistakably more ink than the plain control.
    auto hit = makeSession(QStringLiteral("w"), now);
    const QVector<ChatSession *> sessions{hit.get()};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    auto *searchBox = sidebar.findChild<QLineEdit *>(QStringLiteral("searchBox"));
    QVERIFY(tree);
    QVERIFY(searchBox);
    sidebar.setSessions(sessions);
    searchBox->setText(QStringLiteral("w"));
    sidebar.setSearchResults({hit->id()});

    auto *item = chatItem(tree, hit->id());
    QVERIFY(item);
    const QString html = item->text(0);
    QVERIFY(Qt::mightBeRichText(html)); // the title carries highlight markup
    QVERIFY(html.contains(QStringLiteral("<span")));

    const QColor hl = QApplication::palette().color(QPalette::Highlight);
    const auto countPixels = [&](const QImage &img, auto matches) {
        int count = 0;
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x)
                if (matches(QColor(img.pixel(x, y))))
                    ++count;
        return count;
    };
    const auto paintItem = [&](const QString &text) {
        item->setText(0, text);
        QImage img(272, 24, QImage::Format_ARGB32);
        img.fill(Qt::white);
        QPainter p(&img);
        QStyleOptionViewItem opt;
        opt.rect = QRect(0, 0, 272, 24);
        opt.font = QApplication::font();
        tree->itemDelegate()->paint(&p, opt, tree->indexFromItem(item));
        p.end();
        return img;
    };
    const auto isHighlight = [&](const QColor &c) {
        return qAbs(c.red() - hl.red()) < 30 && qAbs(c.green() - hl.green()) < 30 &&
               qAbs(c.blue() - hl.blue()) < 30;
    };
    // Ink = text glyphs (dark), excluding the highlight background itself.
    const auto isInk = [&](const QColor &c) {
        return c.red() + c.green() + c.blue() < 3 * 200 && !isHighlight(c);
    };

    // Control: the plain title paints only its own glyph.
    const QImage plainImg = paintItem(hit->title());
    const int plainInk = countPixels(plainImg, isInk);
    // The highlighted (rich-text) title must render the highlight span...
    const QImage richImg = paintItem(html);
    const int richHighlight = countPixels(richImg, isHighlight);
    QVERIFY2(richHighlight > 5, "rich-text highlight span was not painted");
    // ...and must NOT also paint the raw HTML markup on top of it.
    const int richInk = countPixels(richImg, isInk);
    qDebug() << "rich ink" << richInk << "plain ink" << plainInk << "highlight" << richHighlight;
    QVERIFY2(richInk <= (plainInk * 3) + 40,
             qPrintable(QStringLiteral("raw markup painted on top: ink %1 vs plain %2")
                            .arg(richInk)
                            .arg(plainInk)));
    item->setText(0, html);
}

void TestSidebar::searchHighlightsTitleMatches() {
    const QDateTime now = QDateTime::currentDateTime();
    auto hit = makeSession(QStringLiteral("Kubernetes Deploy Notes"), now);
    const QVector<ChatSession *> sessions{hit.get()};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    auto *searchBox = sidebar.findChild<QLineEdit *>(QStringLiteral("searchBox"));
    QVERIFY(tree);
    QVERIFY(searchBox);
    sidebar.setSessions(sessions);
    QCOMPARE(chatItem(tree, hit->id())->text(0), QStringLiteral("Kubernetes Deploy Notes"));

    searchBox->setText(QStringLiteral("deploy"));
    sidebar.setSearchResults({hit->id()});

    auto *item = chatItem(tree, hit->id());
    QVERIFY(item);
    const QString text = item->text(0);
    // Case-insensitive match wrapped in a highlight span, rest escaped.
    QVERIFY(text.contains(QStringLiteral("<span")));
    QVERIFY(text.contains(QStringLiteral("Deploy")));
    // The plain title stays available (tooltip) in the title role.
    QCOMPARE(item->data(0, Qt::UserRole + 5).toString(), QStringLiteral("Kubernetes Deploy Notes"));
    QCOMPARE(item->toolTip(0), QStringLiteral("Kubernetes Deploy Notes"));
}

// A chat whose title does not match is still shown when its content matched
// (the id comes from the database search results), without title markup.
void TestSidebar::searchContentMatchShowsChatWithoutTitleMatch() {
    const QDateTime now = QDateTime::currentDateTime();
    auto s = makeSession(QStringLiteral("unrelated title"), now);
    const QVector<ChatSession *> sessions{s.get()};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    auto *searchBox = sidebar.findChild<QLineEdit *>(QStringLiteral("searchBox"));
    QVERIFY(tree);
    QVERIFY(searchBox);
    sidebar.setSessions(sessions);

    searchBox->setText(QStringLiteral("needle"));
    sidebar.setSearchResults({s->id()});

    auto *item = chatItem(tree, s->id());
    QVERIFY(item);
    QCOMPARE(item->text(0), QStringLiteral("unrelated title"));
}

// A search without any match hides all chats and all sections.
void TestSidebar::searchWithoutMatchesHidesEverything() {
    const QDateTime now = QDateTime::currentDateTime();
    auto a = makeSession(QStringLiteral("alpha"), now);
    const QVector<ChatSession *> sessions{a.get()};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    auto *searchBox = sidebar.findChild<QLineEdit *>(QStringLiteral("searchBox"));
    QVERIFY(tree);
    QVERIFY(searchBox);
    sidebar.setSessions(sessions);
    QCOMPARE(countChatItems(tree), 1);

    searchBox->setText(QStringLiteral("zzz"));
    sidebar.setSearchResults({});
    QCOMPARE(countChatItems(tree), 0);
    QCOMPARE(tree->topLevelItemCount(), 0);
}

// Clearing the search restores the full tree and keeps the selected chat
// active (even when the search had hidden it).
void TestSidebar::clearingSearchRestoresTreeAndKeepsSelection() {
    const QDateTime now = QDateTime::currentDateTime();
    auto a = makeSession(QStringLiteral("alpha chat"), now);
    auto b = makeSession(QStringLiteral("beta chat"), now.addDays(-1));
    const QVector<ChatSession *> sessions{a.get(), b.get()};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    auto *searchBox = sidebar.findChild<QLineEdit *>(QStringLiteral("searchBox"));
    QVERIFY(tree);
    QVERIFY(searchBox);
    sidebar.setSessions(sessions);
    sidebar.selectSession(a->id());
    QCOMPARE(sidebar.currentSessionId(), a->id());

    QSignalSpy spy(&sidebar, &Sidebar::searchTextChanged);
    searchBox->setText(QStringLiteral("beta"));
    sidebar.setSearchResults({b->id()});
    // The selected chat has no match and is hidden.
    QVERIFY(!chatItem(tree, a->id()));
    QVERIFY(chatItem(tree, b->id()));
    QCOMPARE(countChatItems(tree), 1);

    // Reset the search: the full tree returns and the selection is back.
    searchBox->setText(QStringLiteral(""));
    QCOMPARE(spy.count(), 2);
    QCOMPARE(sidebar.searchQuery(), QString());
    QCOMPARE(countChatItems(tree), 2);
    QCOMPARE(tree->topLevelItemCount(), 4);
    QCOMPARE(sidebar.currentSessionId(), a->id());
}

// visibleSessionIds() returns the chats currently in the tree in visual
// top-to-bottom order; while a search is active only the matching chats.
void TestSidebar::visibleSessionIdsFollowsTreeOrderAndFilter() {
    const QDateTime now = QDateTime::currentDateTime();
    auto pinned = makeSession(QStringLiteral("pinned chat"), now.addDays(-2));
    pinned->setPinned(true);
    auto today = makeSession(QStringLiteral("today chat"), now);
    auto yesterday = makeSession(QStringLiteral("yesterday chat"), now.addDays(-1));
    const QVector<ChatSession *> sessions{pinned.get(), today.get(), yesterday.get()};

    Sidebar sidebar;
    auto *tree = sidebar.findChild<QTreeWidget *>();
    auto *searchBox = sidebar.findChild<QLineEdit *>(QStringLiteral("searchBox"));
    QVERIFY(tree);
    QVERIFY(searchBox);
    sidebar.setSessions(sessions);

    // Visual order: "Pinned" section first, then the date groups newest first.
    const QList<QUuid> allVisible{pinned->id(), today->id(), yesterday->id()};
    QCOMPARE(sidebar.visibleSessionIds(), allVisible);

    // While searching, only the matching chat is visible (and returned).
    searchBox->setText(QStringLiteral("today"));
    sidebar.setSearchResults({today->id()});
    const QList<QUuid> onlyToday{today->id()};
    QCOMPARE(sidebar.visibleSessionIds(), onlyToday);

    // Clearing the search restores the full visible list.
    searchBox->setText(QStringLiteral(""));
    QCOMPARE(sidebar.visibleSessionIds(), allVisible);
}

// Sidebar is a QWidget, so the test needs a QApplication; force the
// offscreen platform because the CI test runner has no display server.
int main(int argc, char *argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestSidebar test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_sidebar.moc"
