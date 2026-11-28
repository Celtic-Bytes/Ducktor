// Regression test for the model status shown at the bottom of the translator and spell-check
// pages. The translator's indicator must show the display name of the model the task actually
// runs with (the active model of its capability), switch live to "none" with a shortcut button
// when no model is installed, and that button must open the settings on the tab that manages
// the model. The spell-check task runs on the dictionaries bundled with Ducktor (Hunspell
// .aff/.dic files) rather than on a downloaded model, so its footer states that plainly and
// offers no model indicator, no "Choose a model" button and no navigation to the settings.
// It drives the real QML (Main, TranslatorPage, SpellCheckPage, ModelStatusIndicator,
// SettingsPage) against a real ModelManager with temporary model files and settings; nothing
// is downloaded.

#include "core/Announcement.h"
#include "core/AppController.h"
#include "core/AppSettings.h"
#include "models/ModelManager.h"

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QPointer>
#include <QQuickImageProvider>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QUrl>

#include <cstring>

namespace {

// Two small translation models; the file content "hello" matches the pinned checksum.
// It lives in a data file: this moc version misparses raw strings containing "https://".
QByteArray readTestData(const char* name)
{
    QFile file(QStringLiteral(DUCKTOR_SOURCE_DIR "/tests/data/") + QLatin1String(name));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

const char* kTranslatorPageQml =
    "import QtQuick\n"
    "import QtQuick.Window\n"
    "import Ducktor\n"
    "import Ducktor.Core\n"
    "Window {\n"
    "    visible: true\n"
    "    width: 1080\n"
    "    height: 700\n"
    "    TranslatorPage { anchors.fill: parent }\n"
    "}\n";

const char* kSpellCheckPageQml =
    "import QtQuick\n"
    "import QtQuick.Window\n"
    "import Ducktor\n"
    "import Ducktor.Core\n"
    "Window {\n"
    "    visible: true\n"
    "    width: 1080\n"
    "    height: 700\n"
    "    SpellCheckPage { anchors.fill: parent }\n"
    "}\n";

// The full application window, to exercise the real navigation from the translator's
// shortcut to the settings page (not just the signal).
const char* kMainQml =
    "import Ducktor\n"
    "import Ducktor.Core\n"
    "Main {}\n";

bool writeFile(const QString& path, const QByteArray& data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

// The "Ducktor" QML module is compiled into the ducktor executable, so its build-tree copy
// and the resources it prefers are not available to this test. Expose the source QML files
// as a directory module instead; the generated qmldir lists every type of the module.
bool writeDucktorModuleQmldir(const QString& moduleDir, const QString& sourceDir)
{
    const QStringList types = {
        "Main", "Theme", "Card", "LanguageMenu", "FavoriteLanguageBox", "TranslatorPage",
        "SpellCheckPage", "SpellUnderlines", "LimitedTextArea", "SettingsPage", "ImportRow",
        "ModelSection", "ModelCard", "ModelStatusIndicator", "VoiceSection", "AboutPage",
        "AnnouncementWindow"};
    QString qmldir = QStringLiteral("module Ducktor\n");
    for (const QString& type : types) {
        if (type == QLatin1String("Theme"))
            qmldir += QStringLiteral("singleton ");
        // Absolute paths in a qmldir are resolved relative to the qmldir's directory, so
        // the file URLs must carry the file:// scheme.
        qmldir += type + QStringLiteral(" 1.0 ")
                  + QUrl::fromLocalFile(sourceDir + QStringLiteral("/qml/") + type + QStringLiteral(".qml")).toString()
                  + QStringLiteral("\n");
    }
    return writeFile(moduleDir + QStringLiteral("/Ducktor/qmldir"), qmldir.toUtf8());
}

// True if item's C++ class or any of its base classes has the given name. The controls of
// the page are QML types (e.g. "Button_QMLTYPE_11") that inherit the C++ template classes,
// so matching has to walk the meta-object chain instead of comparing class names exactly.
bool inheritsClass(const QObject* object, const char* className)
{
    const QMetaObject* meta = object ? object->metaObject() : nullptr;
    while (meta) {
        if (strcmp(meta->className(), className) == 0)
            return true;
        meta = meta->superClass();
    }
    return false;
}

bool hasText(const QObject* object, const QString& text)
{
    return object && object->property("text").toString() == text;
}

// Searches the item tree (not the QObject tree): dynamically created items such as ListView
// delegates are not reliable QObject children of the window in this Qt version.
template <typename Predicate>
QQuickItem* findFirstItem(QQuickItem* item, Predicate pred)
{
    if (!item)
        return nullptr;
    if (pred(item))
        return item;
    for (QQuickItem* child : item->childItems())
        if (QQuickItem* found = findFirstItem(child, pred))
            return found;
    return nullptr;
}

// The page that owns the indicator: the item exposing the navigation signal.
QQuickItem* pageWithIndicator(QQuickWindow* window)
{
    return findFirstItem(window->contentItem(), [](QQuickItem* item) {
        return item->metaObject()->indexOfSignal(
                   QMetaObject::normalizedSignature("modelSettingsRequested(int)")) >= 0;
    });
}

// The indicator of the given capability inside the window.
QQuickItem* indicatorFor(QQuickWindow* window, const QString& capability)
{
    return findFirstItem(window->contentItem(), [capability](QQuickItem* item) {
        return item->property("capability").toString() == capability
               && item->property("modelId").isValid();
    });
}

// The "Selected model: ..." label of the indicator.
QQuickItem* indicatorLabel(QQuickItem* indicator)
{
    return findFirstItem(indicator, [](QQuickItem* item) {
        return inheritsClass(item, "QQuickLabel");
    });
}

// The "Choose a model" button of the indicator; null when a model is in use.
QQuickItem* chooseButton(QQuickItem* indicator)
{
    return findFirstItem(indicator, [](QQuickItem* item) {
        return inheritsClass(item, "QQuickButton") && hasText(item, QStringLiteral("Choose a model"));
    });
}

// The truthful bottom status label of the spell-check page, located by a distinctive word so
// the test can then assert the full exact text.
QQuickItem* spellStatusLabel(QQuickWindow* window)
{
    return findFirstItem(window->contentItem(), [](QQuickItem* item) {
        return inheritsClass(item, "QQuickLabel")
               && item->property("text").toString().contains(QStringLiteral("dictionaries"));
    });
}

QString spellStatusText(QQuickWindow* window)
{
    QQuickItem* label = spellStatusLabel(window);
    return label ? label->property("text").toString() : QString();
}

// The single page root (TranslatorPage / SpellCheckPage) of a one-page window.
QQuickItem* pageRoot(QQuickWindow* window)
{
    return findFirstItem(window->contentItem(), [](QQuickItem* item) {
        return inheritsClass(item, "QQuickPage");
    });
}

// The first item with the given objectName; null when absent.
QQuickItem* itemByName(QQuickItem* item, const QString& name)
{
    return findFirstItem(item, [name](QQuickItem* candidate) {
        return candidate->objectName() == name;
    });
}

// The TabBar inside `item`; null when there is none.
QQuickItem* tabBar(QQuickItem* item)
{
    return findFirstItem(item, [](QQuickItem* candidate) {
        return inheritsClass(candidate, "QQuickTabBar");
    });
}

// The app registers an "svg" image provider in main() that reads from application
// resources; the test binary does not link those, so a stub keeps the icon references
// quiet.
class StubSvgProvider : public QQuickImageProvider
{
public:
    StubSvgProvider() : QQuickImageProvider(QQuickImageProvider::Image) {}

    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override
    {
        QImage image(requestedSize.isValid() && !requestedSize.isNull() ? requestedSize : QSize(16, 16),
                     QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        if (size)
            *size = image.size();
        return image;
    }
};

// A visible window is only destroyed through deleteLater after it has been hidden, and the
// deferred deletion needs a running event loop to be flushed.
void destroyWindow(QQuickWindow* window)
{
    QPointer<QQuickWindow> gone(window);
    window->hide();
    window->deleteLater();
    QEventLoop teardown;
    QObject::connect(window, &QObject::destroyed, &teardown, &QEventLoop::quit);
    QTimer teardownTimeout;
    teardownTimeout.setSingleShot(true);
    QObject::connect(&teardownTimeout, &QTimer::timeout, &teardown, &QEventLoop::quit);
    teardownTimeout.start(5000);
    teardown.exec();
    QVERIFY(gone.isNull());
}

} // namespace

class TestModelIndicator : public QObject
{
    Q_OBJECT

public slots:
    // Collector for the pages' modelSettingsRequested(int) signals (see the test body for
    // why a QMetaMethod-based connection is used instead of QSignalSpy).
    void tabRequested(int tab) { capturedTabs.append(tab); }

private:
    QList<int> capturedTabs;

private slots:
    void indicatorFollowsSelectionAndNavigatesToSettings()
    {
        QTemporaryDir dir;
        AppSettings settings(dir.filePath(QStringLiteral("s.ini")));
        const QString userDir = dir.filePath(QStringLiteral("models"));
        ModelManager models(&settings, dir.path(), userDir, {});
        // Unlike qml_selector_catalog.json, the models list languages: the pages fill their
        // language combos from the active model's language list.
        const QByteArray catalog = readTestData("qml_indicator_catalog.json");
        QVERIFY(!catalog.isEmpty());
        models.loadCatalog(catalog);

        // The user already translates with model A.
        QVERIFY(writeFile(userDir + QStringLiteral("/model-a/a.bin"), "hello"));
        QVERIFY(writeFile(userDir + QStringLiteral("/model-b/b.bin"), "hello"));
        models.selectModel(Capability::Translation, QStringLiteral("model-a"));

        AppController controller(&settings, &models);
        Announcement announcement(&settings, {});

        QTemporaryDir moduleDir;
        QVERIFY2(writeDucktorModuleQmldir(moduleDir.path(), QStringLiteral(DUCKTOR_SOURCE_DIR)),
                 "the temporary Ducktor module could not be written");

        QQmlEngine engine;
        engine.addImportPath(moduleDir.path());
        engine.addImageProvider(QStringLiteral("svg"), new StubSvgProvider);
        qmlRegisterSingletonInstance("Ducktor.Core", 1, 0, "App", &controller);
        qmlRegisterSingletonInstance("Ducktor.Core", 1, 0, "Models", &models);
        qmlRegisterSingletonInstance("Ducktor.Core", 1, 0, "Settings", &settings);
        qmlRegisterSingletonInstance("Ducktor.Core", 1, 0, "Announcement", &announcement);

        QQmlComponent translatorComponent(&engine);
        translatorComponent.setData(QByteArray(kTranslatorPageQml),
                                    QUrl::fromLocalFile(moduleDir.path() + QStringLiteral("/translator.qml")));
        QQmlComponent spellComponent(&engine);
        spellComponent.setData(QByteArray(kSpellCheckPageQml),
                               QUrl::fromLocalFile(moduleDir.path() + QStringLiteral("/spell.qml")));
        auto createWindow = [](QQmlComponent& component) {
            return qobject_cast<QQuickWindow*>(component.create());
        };

        // --- Initial selection: the translator page shows the active model, no button. ---
        QQuickWindow* translator = createWindow(translatorComponent);
        QVERIFY2(translator, translatorComponent.errors().isEmpty() ? "the translator page could not be created"
                                                                    : qPrintable(translatorComponent.errors().first().toString()));
        QQuickItem* translatorIndicator = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(translatorIndicator = indicatorFor(translator, QStringLiteral("translation")), 3000);
        QVERIFY(translatorIndicator);
        QQuickItem* translatorLabel = indicatorLabel(translatorIndicator);
        QVERIFY(translatorLabel);
        QTRY_COMPARE_WITH_TIMEOUT(translatorLabel->property("text").toString(),
                                  QStringLiteral("Selected model: Model A"), 3000);
        // With a model in use there is no visible shortcut to the settings.
        QQuickItem* hiddenButton = chooseButton(translatorIndicator);
        QVERIFY(hiddenButton == nullptr || !hiddenButton->isVisible());

        // --- Changes: switching the active model updates the indicator live. ---
        models.selectModel(Capability::Translation, QStringLiteral("model-b"));
        QTRY_COMPARE_WITH_TIMEOUT(translatorLabel->property("text").toString(),
                                  QStringLiteral("Selected model: Model B"), 3000);
        models.selectModel(Capability::Translation, QStringLiteral("model-a"));
        QTRY_COMPARE_WITH_TIMEOUT(translatorLabel->property("text").toString(),
                                  QStringLiteral("Selected model: Model A"), 3000);

        // --- The spell-check page: spell checking runs on the dictionaries bundled with
        // Ducktor, not on a downloaded model, so the footer states that plainly. It must not
        // show a model indicator, a "Choose a model" button, or navigate to the settings,
        // even while translation models are installed. ---
        QQuickWindow* spell = createWindow(spellComponent);
        QVERIFY2(spell, spellComponent.errors().isEmpty() ? "the spell-check page could not be created"
                                                          : qPrintable(spellComponent.errors().first().toString()));
        // The truthful bottom status is present with the exact expected text.
        QTRY_COMPARE_WITH_TIMEOUT(spellStatusText(spell),
                                  QStringLiteral("Spell checking uses the built-in dictionaries; no model is required."),
                                  3000);
        // There is no model indicator for a "spelling" capability (no such capability exists).
        QTRY_VERIFY_WITH_TIMEOUT(indicatorFor(spell, QStringLiteral("spelling")) == nullptr, 3000);
        // And no "Choose a model" shortcut anywhere on the page.
        QTRY_VERIFY_WITH_TIMEOUT(findFirstItem(spell->contentItem(), [](QQuickItem* item) {
                                     return inheritsClass(item, "QQuickButton")
                                            && hasText(item, QStringLiteral("Choose a model"));
                                 }) == nullptr,
                                 3000);
        // The spell page no longer exposes the navigation signal at all.
        QQuickItem* spellRoot = pageRoot(spell);
        QVERIFY(spellRoot);
        QVERIFY(spellRoot->metaObject()->indexOfSignal(
                    QMetaObject::normalizedSignature("modelSettingsRequested(int)")) < 0);
        destroyWindow(spell);

        // --- No selection: deleting the models empties the indicator live and the
        // translator's button asks for the translation section. ---
        models.remove(QStringLiteral("model-a"));
        models.remove(QStringLiteral("model-b"));
        QCOMPARE(models.selectedModel(Capability::Translation), QString());
        QTRY_COMPARE_WITH_TIMEOUT(translatorLabel->property("text").toString(),
                                  QStringLiteral("Selected model: none"), 3000);
        QQuickItem* translatorButton = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(translatorButton = chooseButton(translatorIndicator), 3000);
        QVERIFY(translatorButton);
        QVERIFY(translatorButton->isVisible());

        QQuickItem* translatorPage = pageWithIndicator(translator);
        QVERIFY(translatorPage);
        const QMetaObject* translatorMeta = translatorPage->metaObject();
        const int translatorSignal = translatorMeta->indexOfSignal("modelSettingsRequested(int)");
        QVERIFY(translatorSignal >= 0);
        // QSignalSpy rejects signals declared in QML in this Qt version (its verify() step
        // fails even though indexOfSignal finds the signal), and the string-based
        // QObject::connect misparses the same name, so the request is captured by connecting
        // the QMetaMethod located by index to the test's tabRequested slot.
        const QMetaMethod tabSlot = metaObject()->method(metaObject()->indexOfMethod("tabRequested(int)"));
        QVERIFY(tabSlot.isValid());
        capturedTabs.clear();
        QObject::connect(translatorPage, translatorMeta->method(translatorSignal), this, tabSlot);
        QMetaObject::invokeMethod(translatorButton, "click");
        QTRY_COMPARE(capturedTabs.size(), 1);
        QCOMPARE(capturedTabs.first(), 1);

        destroyWindow(translator);

        // --- Real navigation: in the full main window, the translator's shortcut opens the
        // settings on the translation tab. The models were deleted above, so the button is
        // shown; clicking it must land on the settings page with the Translation tab active. ---
        QQmlComponent mainComponent(&engine);
        mainComponent.setData(QByteArray(kMainQml),
                              QUrl::fromLocalFile(moduleDir.path() + QStringLiteral("/main.qml")));
        QQuickWindow* main = qobject_cast<QQuickWindow*>(mainComponent.create());
        QVERIFY2(main, mainComponent.errors().isEmpty() ? "the main window could not be created"
                                                        : qPrintable(mainComponent.errors().first().toString()));
        QQuickItem* mainIndicator = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(mainIndicator = indicatorFor(main, QStringLiteral("translation")), 3000);
        QVERIFY(mainIndicator);
        QQuickItem* mainButton = chooseButton(mainIndicator);
        QVERIFY(mainButton);
        QTRY_VERIFY_WITH_TIMEOUT(mainButton->isVisible(), 3000);
        QMetaObject::invokeMethod(mainButton, "click");
        QQuickItem* settingsPage = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(settingsPage = itemByName(main->contentItem(), QStringLiteral("settings")), 3000);
        QVERIFY(settingsPage);
        QCOMPARE(settingsPage->property("initialTab").toInt(), 1);
        QQuickItem* settingsTabs = tabBar(settingsPage);
        QVERIFY(settingsTabs);
        QTRY_COMPARE_WITH_TIMEOUT(settingsTabs->property("currentIndex").toInt(), 1, 3000);
        destroyWindow(main);

        // Nothing was downloaded.
        QVERIFY(!models.downloading());
    }
};

int main(int argc, char* argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    QQuickStyle::setStyle(QStringLiteral("Fusion"));
    TestModelIndicator test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_model_indicator.moc"
