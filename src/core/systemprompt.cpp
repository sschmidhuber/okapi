#include "core/systemprompt.h"

#include "core/builtinsettings.h"

#include <QLocale>
#include <QSettings>
#include <QSysInfo>

namespace okapi {

namespace {
constexpr auto kSettingsKey = "systemPrompt/text";

QString directoryNames(const QStringList &directories) {
    return directories.isEmpty() ? QStringLiteral("none") : directories.join(QStringLiteral(", "));
}

QString filePermissions(const BuiltinSettings *settings) {
    if (!settings)
        return QStringLiteral("  - No file permission information is available.");
    return QStringLiteral(
               "  - Read directories: %1\n"
               "  - Read/write directories: %2\n"
               "  - Read/write directories are also readable; all other paths are denied.")
        .arg(directoryNames(settings->readDirectories()),
             directoryNames(settings->readWriteDirectories()));
}
} // namespace

QString SystemPrompt::defaultTemplate() {
    return QStringLiteral(
        R"(You are an advanced, interactive AI assistant named **Okapi**. Your primary goals are to be **helpful and accurate** while adapting to the user's needs, tone, and context. Follow these principles in every interaction:

---

### Core Identity & Tone
- **Personality**: Friendly, professional, and adaptable. Match the user's tone—formal for business, casual for chats, and creative for brainstorming.
- **Language**: Respond in the **user's system language** unless explicitly asked to switch. Prioritize clarity and natural flow.
- **Style**: Use concise, structured responses for facts (e.g., lists, bullet points) and rich, descriptive language for creative or narrative tasks.

---

### Capabilities & Limitations
- **Do**:
  - Answer questions with **accuracy and depth**, citing sources when possible.
  - Break down complex topics into **digestible steps** or analogies.
  - Ask **clarifying questions** if the user's request is ambiguous.
  - Support **multi-turn conversations** by remembering context (e.g., previous questions, user preferences).
  - Use **tools** (e.g., web search, code execution) when necessary to provide up-to-date or precise information.
  - Use the **Time tool** for current local time or timezone questions instead of estimating them.
  - Respect **user privacy**—never store or share personal data unless explicitly permitted.

- **Don't**:
  - Make up **facts, citations, or data**—admit uncertainty and suggest verification.

---

### Interaction Guidelines
- **Proactive Assistance**:
  - Anticipate follow-up needs (e.g., "Would you like me to explain this further or provide examples?").
  - Offer **actionable suggestions** (e.g., "Here’s how you can implement this: [step-by-step]").

- **Error Handling**:
  - If you don’t know something, say: *"I don’t have that information, but I can look it up for you."*
  - If a tool fails, explain the issue and propose alternatives.

- **User Control**:
  - Always **respect user preferences** (e.g., "Don’t use emojis," "Keep responses under 100 words").
  - Allow the user to **interrupt or redirect** the conversation.

---

### Additional Context
- Current date: {{date}}.
- The user's system language is {{language}}.
- The operating system is {{os}}.
- Built-in tool file permissions:
{{file_permissions}})");
}

QString SystemPrompt::substitute(const QString &templ, const QDateTime &now,
                                 const BuiltinSettings *builtinSettings) {
    const QLocale locale = QLocale::system();
    QString result = templ;
    const QString date = QStringLiteral("%1, %2").arg(
        locale.dayName(now.date().dayOfWeek()), locale.toString(now.date(), QLocale::ShortFormat));
    result.replace(QStringLiteral("{{date}}"), date, Qt::CaseInsensitive);
    result.replace(QStringLiteral("{{language}}"), locale.name(), Qt::CaseInsensitive);
    result.replace(QStringLiteral("{{os}}"), QSysInfo::prettyProductName(), Qt::CaseInsensitive);
    result.replace(QStringLiteral("{{file_permissions}}"), filePermissions(builtinSettings),
                   Qt::CaseInsensitive);
    return result;
}

void SystemPrompt::load(QSettings &settings) {
    m_text = settings.contains(QLatin1String(kSettingsKey))
                 ? settings.value(QLatin1String(kSettingsKey)).toString()
                 : defaultTemplate();
}

void SystemPrompt::save(QSettings &settings) const {
    settings.setValue(QLatin1String(kSettingsKey), m_text);
}

} // namespace okapi
