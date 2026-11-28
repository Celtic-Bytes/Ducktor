// Regression test for the "Model in use" selector in the settings UI. Selecting an
// already-installed model with the "Use" button of its card must move the ComboBox even
// though the installed set does not change. It drives the real QML (SettingsPage,
// ModelSection, ModelCard) against a real ModelManager with temporary model files and
// settings; nothing is downloaded.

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

#include <cstring>

namespace {

// Two small translation models; the file content "hello" matches the pinned checksum.
// It lives in a data file: this moc version misparses raw strings containing "https://".
QByteArray readTestData(const char* name)
{
    QFile file(QStringLiteral(DUCKTOR_SOURCE_DIR "/tests/data/") + QLatin1String(name));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

const char* kSettingsPageQml =
    "import QtQuick\n"
    "import QtQuick.Window\n"
    "import Ducktor\n"
    "import Ducktor.Core\n"
    "Window {\n"
    "    visible: true\n"
    "    width: 900\n"
    "    height: 700\n"
    "    SettingsPage { anchors.fill: parent }\n"
    "}\n";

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

// Clicks the Translation tab of the real settings page.
void openTranslationTab(const QQuickWindow* window)
{
    QQuickItem* tab = findFirstItem(window->contentItem(), [](QQuickItem* item) {
        return inheritsClass(item, "QQuickTabButton") && hasText(item, QStringLiteral("Translation"));
    });
    if (!tab)
        QFAIL("the Translation tab was not found in the settings page");
    QMetaObject::invokeMethod(tab, "click");
}

// Finds the "Use" button of the card for the given model.
QQuickItem* useButton(const QQuickWindow* window, const QString& modelId)
{
    QQuickItem* card = findFirstItem(window->contentItem(),
                                     [modelId](QQuickItem* item) {
                                         return item->property("modelId").toString() == modelId;
                                     });
    if (!card)
        return nullptr;
    return findFirstItem(card, [](QQuickItem* item) {
        return inheritsClass(item, "QQuickButton") && hasText(item, QStringLiteral("Use"));
    });
}

// Finds the "Model in use" ComboBox of the translation section.
QQuickItem* selector(const QQuickWindow* window)
{
    QQuickItem* section = findFirstItem(window->contentItem(), [](QQuickItem* item) {
        return item->property("capability").toString() == QStringLiteral("translation")
               && item->property("listModel").isValid();
    });
    if (!section)
        return nullptr;
    return findFirstItem(section, [](QQuickItem* item) {
        return inheritsClass(item, "QQuickComboBox");
    });
}

// The app registers an "svg" image provider in main() that reads from application
// resources; the test binary does not link those, so a stub keeps the icon references
// (download/delete buttons) quiet.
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

} // namespace

class TestQml : public QObject
{
    Q_OBJECT

private slots:
    void selectorFollowsModelSelection()
    {
        QTemporaryDir dir;
        AppSettings settings(dir.filePath(QStringLiteral("s.ini")));
        const QString userDir = dir.filePath(QStringLiteral("models"));
        ModelManager models(&settings, dir.path(), userDir, {});
        const QByteArray catalog = readTestData("qml_selector_catalog.json");
        QVERIFY(!catalog.isEmpty());
        models.loadCatalog(catalog);
        QVERIFY(writeFile(userDir + QStringLiteral("/model-a/a.bin"), "hello"));
        QVERIFY(writeFile(userDir + QStringLiteral("/model-b/b.bin"), "hello"));
        QVERIFY(models.isInstalled(QStringLiteral("model-a")));
        QVERIFY(models.isInstalled(QStringLiteral("model-b")));

        // The user already translates with model A.
        models.selectModel(Capability::Translation, QStringLiteral("model-a"));
        QCOMPARE(models.selectedModel(Capability::Translation), QStringLiteral("model-a"));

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
        QQmlComponent component(&engine);
        component.setData(QByteArray(kSettingsPageQml),
                          QUrl::fromLocalFile(moduleDir.path() + QStringLiteral("/page.qml")));
        auto createPage = [&component]() {
            return qobject_cast<QQuickWindow*>(component.create());
        };
        QQuickWindow* window = createPage();
        QVERIFY2(window, component.errors().isEmpty() ? "the settings page could not be created"
                                                      : qPrintable(component.errors().first().toString()));
        openTranslationTab(window);

        QTRY_VERIFY_WITH_TIMEOUT(selector(window), 3000);
        QQuickItem* combo = selector(window);
        QTRY_COMPARE_WITH_TIMEOUT(combo->property("currentValue").toString(), QStringLiteral("model-a"), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(combo->property("displayText").toString(), QStringLiteral("Model A"), 3000);

        // Select model B with the "Use" button of its card; the installed set does not change.
        // The card is a lazy ListView delegate, so retry until it exists.
        QQuickItem* useB = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(useB = useButton(window, QStringLiteral("model-b")), 3000);
        QVERIFY(useB->isVisible());
        QMetaObject::invokeMethod(useB, "click");

        // The selection is persisted immediately...
        QCOMPARE(models.selectedModel(Capability::Translation), QStringLiteral("model-b"));
        // ...and the visible selector must follow it.
        QTRY_COMPARE_WITH_TIMEOUT(combo->property("currentValue").toString(), QStringLiteral("model-b"), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(combo->property("displayText").toString(), QStringLiteral("Model B"), 3000);

        // Switch back through the selector itself: a user pick moves the currentIndex and
        // then emits activated(index), so both steps are reproduced.
        QTRY_COMPARE_WITH_TIMEOUT(combo->property("count").toInt(), 2, 3000);
        combo->setProperty("currentIndex", 0);
        QMetaObject::invokeMethod(combo, "activated", Q_ARG(int, 0));
        QTRY_COMPARE_WITH_TIMEOUT(combo->property("currentValue").toString(), QStringLiteral("model-a"), 3000);
        QCOMPARE(models.selectedModel(Capability::Translation), QStringLiteral("model-a"));

        // A further revision with the same installed set must not move the selector.
        models.relocalize();
        QTRY_COMPARE_WITH_TIMEOUT(combo->property("currentValue").toString(), QStringLiteral("model-a"), 3000);

        // Two rapid selections: the most recent one must win, whatever the asynchronous
        // resyncs interleave.
        models.selectModel(Capability::Translation, QStringLiteral("model-b"));
        models.selectModel(Capability::Translation, QStringLiteral("model-a"));
        QTRY_COMPARE_WITH_TIMEOUT(combo->property("currentValue").toString(), QStringLiteral("model-a"), 3000);
        QCOMPARE(models.selectedModel(Capability::Translation), QStringLiteral("model-a"));

        // Reopening the page shows the persisted selection. A visible window is only
        // destroyed through deleteLater after it has been hidden, and the deferred
        // deletion needs a running event loop to be flushed.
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
        window = createPage();
        QVERIFY2(window, "the settings page could not be created a second time");
        openTranslationTab(window);
        QTRY_VERIFY_WITH_TIMEOUT(selector(window), 3000);
        QQuickItem* reopenedCombo = selector(window);
        QTRY_COMPARE_WITH_TIMEOUT(reopenedCombo->property("currentValue").toString(), QStringLiteral("model-a"), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(reopenedCombo->property("displayText").toString(), QStringLiteral("Model A"), 3000);

        // Nothing was downloaded and the model files are untouched.
        QVERIFY(!models.downloading());
        QVERIFY(QFileInfo(userDir + QStringLiteral("/model-a/a.bin")).exists());
        QVERIFY(QFileInfo(userDir + QStringLiteral("/model-b/b.bin")).exists());
    }
};

int main(int argc, char* argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    QQuickStyle::setStyle(QStringLiteral("Fusion"));
    TestQml test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_qml.moc"
