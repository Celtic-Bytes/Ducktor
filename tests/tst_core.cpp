#include "audio/AudioDsp.h"
#include "core/Announcement.h"
#include "core/AppController.h"
#include "core/AppSettings.h"
#include "core/Languages.h"
#include "core/Paths.h"
#include "engines/FrameParser.h"
#include "models/ModelCatalog.h"
#include "models/ModelManager.h"
#include "segmenter.hpp"
#include "spellcheck.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

#include <chrono>
#include <cmath>

namespace {

const QByteArray kHelloSha = "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824";

QByteArray readTestData(const char* name)
{
    QFile file(QStringLiteral(DUCKTOR_SOURCE_DIR "/tests/data/") + QLatin1String(name));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QByteArray tinyCatalog()
{
    return readTestData("tiny_catalog.json");
}

bool writeFile(const QString& path, const QByteArray& data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

// QSettings instances in the same process share a cache, so persistence is checked against the
// raw file, not through another QSettings.
QByteArray readRawIni(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QString reassemble(const std::vector<ducktor::seg::Segment>& segments)
{
    std::string out;
    for (const auto& s : segments)
        out += s.prefix + s.text + s.suffix;
    return QString::fromStdString(out);
}

} // namespace

class TestCore : public QObject
{
    Q_OBJECT

private slots:
    void segmenterKeepsLayout()
    {
        QVERIFY(ducktor::seg::split("", 1500).empty());
        const std::string text = "  Hola mundo.  \n\nAdiós";
        const auto segments = ducktor::seg::split(text, 1500);
        QCOMPARE(reassemble(segments), QString::fromStdString(text));
        QCOMPARE(segments.size(), std::size_t(3));
        QVERIFY(segments[0].translate);
        QCOMPARE(segments[0].text, std::string("Hola mundo."));
        QVERIFY(!segments[1].translate);
    }

    void segmenterSplitsLongText()
    {
        std::string text;
        for (int i = 0; i < 60; ++i)
            text += "Esta es la frase número " + std::to_string(i) + ". ";
        const auto segments = ducktor::seg::split(text, 200);
        QVERIFY(segments.size() > 1);
        for (const auto& s : segments) {
            QVERIFY(s.translate);
            QVERIFY(s.text.size() <= 200);
            QVERIFY(!s.text.empty());
        }
    }

    void segmenterRespectsUtf8()
    {
        std::string text;
        for (int i = 0; i < 1000; ++i)
            text += "ñ";
        const auto parts = ducktor::seg::splitLong(text, 101);
        std::size_t total = 0;
        for (const std::string& part : parts) {
            QVERIFY(part.size() <= 101);
            QVERIFY((static_cast<unsigned char>(part.front()) & 0xC0) != 0x80);
            QCOMPARE(QString::fromUtf8(part.data(), qsizetype(part.size())).toUtf8().size(), qsizetype(part.size()));
            total += part.size();
        }
        QCOMPARE(total, text.size());
    }

    void spellTokenizerSplitsWords()
    {
        const auto tokens = ducktor::spell::tokenize("Hello world");
        QCOMPARE(tokens.size(), std::size_t(2));
        QCOMPARE(tokens[0].utf8Start, std::size_t(0));
        QCOMPARE(tokens[0].utf8End, std::size_t(5));
        QCOMPARE(tokens[0].utf16Start, std::size_t(0));
        QCOMPARE(tokens[0].utf16End, std::size_t(5));
        QCOMPARE(tokens[1].utf8Start, std::size_t(6));
        QCOMPARE(tokens[1].utf8End, std::size_t(11));
        QCOMPARE(tokens[1].utf16Start, std::size_t(6));
        QCOMPARE(tokens[1].utf16End, std::size_t(11));
    }

    void spellTokenizerKeepsApostrophesAndHyphens()
    {
        // "l'ortografía" keeps its apostrophe, "co-autor" its hyphen, and the trailing
        // hyphen of "test-" is not part of a word. á makes the UTF-8 and UTF-16 offsets diverge.
        const auto tokens = ducktor::spell::tokenize("l'ortografía co-autor test-");
        QCOMPARE(tokens.size(), std::size_t(3));
        QCOMPARE(tokens[0].utf8Start, std::size_t(0));
        QCOMPARE(tokens[0].utf8End, std::size_t(13)); // 12 code points, one of them two bytes
        QCOMPARE(tokens[0].utf16Start, std::size_t(0));
        QCOMPARE(tokens[0].utf16End, std::size_t(12));
        QCOMPARE(tokens[1].utf8Start, std::size_t(14)); // "l'ortografía" is 13 bytes
        QCOMPARE(tokens[1].utf8End, std::size_t(22));
        QCOMPARE(tokens[1].utf16Start, std::size_t(13));
        QCOMPARE(tokens[1].utf16End, std::size_t(21));
        QCOMPARE(tokens[2].utf8Start, std::size_t(23));
        QCOMPARE(tokens[2].utf8End, std::size_t(27));
        QCOMPARE(tokens[2].utf16Start, std::size_t(22));
        QCOMPARE(tokens[2].utf16End, std::size_t(26));

        const auto leading = ducktor::spell::tokenize("'hello");
        QCOMPARE(leading.size(), std::size_t(1));
        QCOMPARE(leading[0].utf8Start, std::size_t(1)); // a leading apostrophe is not a word character
    }

    void spellTokenizerCountsUtf16Units()
    {
        // é is two bytes in UTF-8 but one UTF-16 unit; the emoji is one code point but two units.
        QCOMPARE(ducktor::spell::utf16Length("héllo"), std::size_t(5));
        QCOMPARE(ducktor::spell::utf16Length("a\U0001F600b"), std::size_t(4));

        const auto tokens = ducktor::spell::tokenize("a\U0001F600b");
        QCOMPARE(tokens.size(), std::size_t(2));
        QCOMPARE(tokens[0].utf8Start, std::size_t(0));
        QCOMPARE(tokens[0].utf8End, std::size_t(1));
        QCOMPARE(tokens[0].utf16Start, std::size_t(0));
        QCOMPARE(tokens[0].utf16End, std::size_t(1));
        QCOMPARE(tokens[1].utf8Start, std::size_t(5)); // "a" + the four-byte emoji
        QCOMPARE(tokens[1].utf8End, std::size_t(6));
        QCOMPARE(tokens[1].utf16Start, std::size_t(3));
        QCOMPARE(tokens[1].utf16End, std::size_t(4));
    }

    void spellTokenizerHandlesScriptsAndPunctuation()
    {
        const auto greek = ducktor::spell::tokenize("\xCE\xB3\xCE\xB5\xCE\xB9\xCE\xB1"); // γεια
        QCOMPARE(greek.size(), std::size_t(1));
        QCOMPARE(greek[0].utf8Length(), std::size_t(8)); // four code points, two bytes each
        QCOMPARE(greek[0].utf16Length(), std::size_t(4));

        const auto cjk = ducktor::spell::tokenize("hola \xE4\xBD\xA0\xE5\xA5\xBD world"); // hola 你好 world
        QCOMPARE(cjk.size(), std::size_t(3));
        QCOMPARE(cjk[1].utf8Start, std::size_t(5));
        QCOMPARE(cjk[1].utf8End, std::size_t(11));
        QCOMPARE(cjk[1].utf16Start, std::size_t(5));
        QCOMPARE(cjk[1].utf16End, std::size_t(7));

        const auto numbers = ducktor::spell::tokenize("abc123def");
        QCOMPARE(numbers.size(), std::size_t(2));
        QCOMPARE(numbers[0].utf8End, std::size_t(3));
        QCOMPARE(numbers[1].utf8Start, std::size_t(6));

        QVERIFY(ducktor::spell::tokenize("").empty());
        QVERIFY(ducktor::spell::tokenize("123 !!!").empty());
    }

    void frameParserHandlesFragments()
    {
        const QByteArray data = encodeFrame({"RESULT", "7", "1"}, "hola") + encodeFrame({"READY", "0"}, {});
        FrameParser parser;
        QList<EngineFrame> frames;
        for (const char c : data)
            QVERIFY(parser.feed(QByteArray(1, c), frames));
        QCOMPARE(frames.size(), 2);
        QCOMPARE(frames[0].command(), QByteArray("RESULT"));
        QCOMPARE(frames[0].field(1), QByteArray("7"));
        QCOMPARE(frames[0].payload, QByteArray("hola"));
        QCOMPARE(frames[1].command(), QByteArray("READY"));
    }

    void frameParserRejectsAbuse()
    {
        QList<EngineFrame> frames;
        FrameParser longHeader;
        QVERIFY(!longHeader.feed(QByteArray(400, 'A'), frames));
        FrameParser hugePayload;
        QVERIFY(!hugePayload.feed("AUDIO 1 99999999999\n", frames));
        FrameParser badSize;
        QVERIFY(!badSize.feed("AUDIO 1 abc\n", frames));
        QVERIFY(frames.isEmpty());
    }

    void frameParserReassemblesSplitHeaderAndPayload()
    {
        // The helper tests rely on this reassembly when a frame's header and payload arrive in
        // separate chunks; pin it with explicit split points.
        const QByteArray frame = encodeFrame({"RESULT", "42", "1"}, "El gato está en la mesa.");
        const int headerEnd = frame.indexOf('\n') + 1;
        QVERIFY(headerEnd > 0);
        FrameParser parser;
        QList<EngineFrame> frames;
        QVERIFY(parser.feed(frame.left(9), frames));              // part of the header
        QVERIFY(frames.isEmpty());
        QVERIFY(parser.feed(frame.mid(9, headerEnd - 9), frames)); // rest of the header
        QVERIFY(frames.isEmpty());
        QVERIFY(parser.feed(frame.mid(headerEnd, 10), frames));   // part of the payload
        QVERIFY(frames.isEmpty());
        QVERIFY(parser.feed(frame.mid(headerEnd + 10), frames));  // rest of the payload
        QCOMPARE(frames.size(), 1);
        QCOMPARE(frames[0].command(), QByteArray("RESULT"));
        QCOMPARE(frames[0].field(1), QByteArray("42"));
        QCOMPARE(frames[0].payload, QByteArray("El gato está en la mesa."));
    }

    void bundledCatalogIsValid()
    {
        QFile file(QStringLiteral(DUCKTOR_SOURCE_DIR "/resources/models.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QStringList warnings;
        const QList<ModelInfo> models = ModelCatalog::parse(file.readAll(), &warnings);
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join(QLatin1Char('\n'))));
        for (const QString& capability : {Capability::Translation, Capability::SpeechToText, Capability::TextToSpeech}) {
            bool hasAvailable = false;
            for (const ModelInfo& info : models)
                hasAvailable = hasAvailable || (info.capability == capability && info.available);
            QVERIFY2(hasAvailable, qPrintable(capability));
        }
    }

    void catalogRejectsUnsafeEntries()
    {
        const QByteArray json = readTestData("unsafe_catalog.json");
        QVERIFY(!json.isEmpty());
        QStringList warnings;
        QVERIFY(ModelCatalog::parse(json, &warnings).isEmpty());
        QCOMPARE(warnings.size(), 5);
    }

    void bundledCatalogHasHyMt3Models()
    {
        QFile file(QStringLiteral(DUCKTOR_SOURCE_DIR "/resources/models.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QStringList warnings;
        const QList<ModelInfo> models = ModelCatalog::parse(file.readAll(), &warnings);
        QVERIFY(warnings.isEmpty());

        const ModelInfo* small = nullptr;
        const ModelInfo* big = nullptr;
        for (const ModelInfo& info : models) {
            if (info.id == QLatin1String("hy-mt3-1.8b-q4km"))
                small = &info;
            if (info.id == QLatin1String("hy-mt3-7b-q4km"))
                big = &info;
        }
        QVERIFY(small);
        QVERIFY(big);

        // Both entries share the same metadata shape.
        const ModelInfo* entries[2] = {small, big};
        for (const ModelInfo* info : entries) {
            QCOMPARE(info->capability, Capability::Translation);
            QCOMPARE(info->engine, QLatin1String("llama"));
            QVERIFY(info->available);
            QCOMPARE(info->released, QLatin1String("2026-11-24"));
            QCOMPARE(info->license, QLatin1String("Apache-2.0"));

            // Every catalog language must be a known app language, and Catalan must be present.
            QCOMPARE(info->languages.size(), 22);
            for (const QString& code : info->languages)
                QVERIFY2(Languages::find(code) != nullptr, qPrintable(code));
            QVERIFY(info->languages.contains(QLatin1String("ca")));

            // Official Hy-MT3 sampler preset, English prompts, no thinking mode.
            QCOMPARE(info->options.value(QLatin1String("sampling")).toString(), QLatin1String("hymt3"));
            QCOMPARE(info->options.value(QLatin1String("promptLanguage")).toString(), QLatin1String("en"));
            QCOMPARE(info->options.value(QLatin1String("noThink")).toBool(), false);
            QCOMPARE(info->options.value(QLatin1String("contextSize")).toInt(), 4096);

            QCOMPARE(info->files.size(), 1);
            QVERIFY(info->files.first().url.isValid());
            QVERIFY(!info->files.first().sha256.isEmpty());
            QVERIFY(info->files.first().size > 0);
        }

        // Neither Hy-MT3 model is experimental; the 7B model is the recommended one.
        QVERIFY(!small->experimental);
        QVERIFY(!small->recommended);
        QVERIFY(!big->experimental);
        QVERIFY(big->recommended);

        // Pinned LFS metadata from the Hugging Face API.
        QCOMPARE(small->files.first().name, QLatin1String("Hy-MT3-1.8B-Q4_K_M.gguf"));
        QCOMPARE(small->files.first().size, qint64(1348432160));
        QCOMPARE(small->files.first().sha256,
                 QByteArrayLiteral("bae6e591103654ff43ef0de7d1492f6e6df1f955505f6bb2cc52e86fc399a942"));
        QCOMPARE(big->files.first().name, QLatin1String("Hy-MT3-7B-Q4_K_M.gguf"));
        QCOMPARE(big->files.first().size, qint64(5145531232));
        QCOMPARE(big->files.first().sha256,
                 QByteArrayLiteral("e08a5098918c6615e1a84fbe714637237bfdc832e17761bdde4bb65878eb17c9"));

        // The recommended translation model is Hy-MT3 7B.
        for (const ModelInfo& info : models)
            if (info.capability == Capability::Translation)
                QCOMPARE(info.recommended, info.id == QLatin1String("hy-mt3-7b-q4km"));

        // The Hy-MT2 entries were retired from the catalog.
        for (const ModelInfo& info : models)
            QVERIFY2(!info.id.startsWith(QLatin1String("hy-mt2")), qPrintable(info.id));
    }

    void settingsClampLimits()
    {
        QTemporaryDir dir;
        AppSettings settings(dir.filePath(QStringLiteral("s.ini")));
        QCOMPARE(settings.maxInputChars(), AppSettings::kHardMaxInputChars);
        settings.setMaxInputChars(3'000'000);
        QCOMPARE(settings.maxInputChars(), AppSettings::kHardMaxInputChars);
        settings.setMaxInputChars(1);
        QCOMPARE(settings.maxInputChars(), AppSettings::kMinInputChars);
        settings.setMaxRecordingSeconds(20 * 3600);
        QCOMPARE(settings.maxRecordingSeconds(), AppSettings::kHardMaxRecordingSeconds);
    }

    void settingsPersistSpellLanguage()
    {
        QTemporaryDir dir;
        AppSettings settings(dir.filePath(QStringLiteral("s.ini")));
        // English is the default spell-check language, independent of the interface language.
        QCOMPARE(settings.spellLanguage(), QStringLiteral("en"));

        settings.setSpellLanguage(QStringLiteral("es"));
        QCOMPARE(settings.spellLanguage(), QStringLiteral("es"));
        settings.sync();
        const QByteArray raw = readRawIni(dir.filePath(QStringLiteral("s.ini")));
        QVERIFY(raw.contains("[spell]"));
        QVERIFY(raw.contains("language=es"));

        // A new instance over the same settings file keeps the choice.
        AppSettings reloaded(dir.filePath(QStringLiteral("s.ini")));
        QCOMPARE(reloaded.spellLanguage(), QStringLiteral("es"));

        // Unknown codes are ignored; the previous value is kept.
        reloaded.setSpellLanguage(QStringLiteral("xx"));
        QCOMPARE(reloaded.spellLanguage(), QStringLiteral("es"));
        reloaded.setSpellLanguage(QStringLiteral("it"));
        QCOMPARE(reloaded.spellLanguage(), QStringLiteral("it"));
    }

    void settingsPersistFavoriteLanguages()
    {
        QTemporaryDir dir;
        AppSettings settings(dir.filePath(QStringLiteral("s.ini")));
        const QStringList none;
        QCOMPARE(settings.favoriteLanguages(), none);

        settings.toggleFavoriteLanguage(QStringLiteral("es"));
        const QStringList esOnly{QStringLiteral("es")};
        QCOMPARE(settings.favoriteLanguages(), esOnly);
        settings.toggleFavoriteLanguage(QStringLiteral("fr"));
        const QStringList esFr{QStringLiteral("es"), QStringLiteral("fr")};
        QCOMPARE(settings.favoriteLanguages(), esFr);

        // Toggling an existing favorite removes it, preserving the order of the rest.
        settings.toggleFavoriteLanguage(QStringLiteral("es"));
        const QStringList frOnly{QStringLiteral("fr")};
        QCOMPARE(settings.favoriteLanguages(), frOnly);

        settings.sync();
        const QByteArray raw = readRawIni(dir.filePath(QStringLiteral("s.ini")));
        QVERIFY(raw.contains("favorites"));

        AppSettings reloaded(dir.filePath(QStringLiteral("s.ini")));
        QCOMPARE(reloaded.favoriteLanguages(), frOnly);

        // Duplicate-free replacement and toggling are reflected by a new instance.
        reloaded.setFavoriteLanguages({QStringLiteral("de"), QStringLiteral("de"), QStringLiteral("it")});
        const QStringList deIt{QStringLiteral("de"), QStringLiteral("it")};
        QCOMPARE(reloaded.favoriteLanguages(), deIt);
    }

    void controllerEnforcesTextLimit()
    {
        QTemporaryDir dir;
        AppSettings settings(dir.filePath(QStringLiteral("s.ini")));
        ModelManager models(&settings, dir.path(), dir.filePath(QStringLiteral("models")), {});
        AppController controller(&settings, &models);

        QVERIFY(controller.fitsLimit(4990, 0, 10, 5000));
        QVERIFY(!controller.fitsLimit(4990, 0, 11, 5000));
        QVERIFY(controller.fitsLimit(5000, 100, 100, 5000));
        QVERIFY(!controller.fitsLimit(0, 0, 3'000'000, 5000));

        QSignalSpy notices(&controller, &AppController::notice);
        controller.translate(QString(5001, QLatin1Char('a')), QStringLiteral("auto"), QStringLiteral("en"));
        QCOMPARE(notices.size(), 1);
        QVERIFY(!controller.busy());
        controller.translate(QStringLiteral("hola"), QStringLiteral("auto"), QStringLiteral("en"));
        QCOMPARE(notices.size(), 2);
        QVERIFY(!controller.busy());
    }

    void controllerChecksSpellingEndToEnd()
    {
        // Full path through the helper process, the protocol and Hunspell; it only runs when
        // the spell-check engine is part of this build (ui-only skips it).
        const QString helper = QCoreApplication::applicationDirPath() + QStringLiteral("/ducktor-spellcheck");
        if (!QFileInfo(helper).isExecutable())
            QSKIP("the spell-check engine is not built into this tree");

        QTemporaryDir dir;
        AppSettings settings(dir.filePath(QStringLiteral("s.ini")));
        ModelManager models(&settings, dir.path(), dir.filePath(QStringLiteral("models")), {});
        AppController controller(&settings, &models);

        controller.checkSpelling(QStringLiteral("Hola mun do. La ortografia es im portante."), QStringLiteral("es"));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 20000);

        const QVariantList issues = controller.spellingIssues();
        QCOMPARE(issues.size(), 3);
        const QVariantMap first = issues.at(0).toMap();
        QCOMPARE(first.value("word").toString(), QStringLiteral("mun"));
        QCOMPARE(first.value("start").toInt(), 5);
        QCOMPARE(first.value("end").toInt(), 8);
        const QVariantMap second = issues.at(1).toMap();
        QCOMPARE(second.value("word").toString(), QStringLiteral("ortografia"));
        QVERIFY(second.value("suggestions").toStringList().contains(QStringLiteral("ortografía")));
    }

    void translateHelperRunsHyMt3Preset()
    {
        // Full path through the translation helper with the Hy-MT3 sampler preset (repetition
        // penalty, top-k, top-p, temperature, random dist). It only runs when the engine is
        // part of this build (ui-only skips it) and a GGUF model is provided via
        // DUCKTOR_TEST_MODEL. The preset samples with a random seed, so this test asserts the
        // protocol and generation, while output language is covered by the smoke matrix.
        const QString helper = Paths::engineExecutable(QStringLiteral("ducktor-translate"));
        if (helper.isEmpty())
            QSKIP("the translation engine is not built into this tree");
        const QString model = QString::fromLocal8Bit(qgetenv("DUCKTOR_TEST_MODEL"));
        if (model.isEmpty() || !QFileInfo(model).isReadable())
            QSKIP("no model was provided via DUCKTOR_TEST_MODEL");

        QProcess process;
        process.start(helper, {QStringLiteral("--model"), model,
                               QStringLiteral("--ctx"), QStringLiteral("4096"),
                               QStringLiteral("--threads"), QStringLiteral("2"),
                               QStringLiteral("--prompt-language"), QStringLiteral("en"),
                               QStringLiteral("--sampling"), QStringLiteral("hymt3")});
        QVERIFY(process.waitForStarted(10'000));

        const QByteArray payload = "English\x1fSpanish\x1fThe cat is on the table.";
        process.write(QByteArrayLiteral("TRANSLATE 1 ") + QByteArray::number(payload.size())
                      + QByteArrayLiteral("\n") + payload + QByteArrayLiteral("QUIT 0\n"));

        // FrameParser reassembles frames whose header and payload arrive in arbitrary chunks.
        FrameParser parser;
        QList<EngineFrame> frames;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
        QByteArray result;
        while (result.isEmpty()) {
            const bool ready = process.waitForReadyRead(250);
            if (!parser.feed(process.readAllStandardOutput(), frames)) {
                QTest::qFail("the translation helper sent an invalid protocol frame",
                             __FILE__, __LINE__);
                return;
            }
            for (const EngineFrame& frame : frames) {
                if (frame.command() == QLatin1String("RESULT"))
                    result = frame.payload;
                else if (frame.command() == QLatin1String("ERROR")) {
                    QTest::qFail(qPrintable("helper error: " + QString::fromUtf8(frame.payload)),
                                 __FILE__, __LINE__);
                    return;
                }
            }
            frames.clear();
            if (std::chrono::steady_clock::now() > deadline) {
                QTest::qFail("timed out waiting for the translation helper", __FILE__, __LINE__);
                return;
            }
            if (!ready && process.state() == QProcess::NotRunning) {
                QTest::qFail(qPrintable("the translation helper exited before answering "
                                        "(status " + QString::number(process.exitStatus())
                                        + ", code " + QString::number(process.exitCode()) + "): "
                                        + QString::fromLocal8Bit(process.readAllStandardError())),
                             __FILE__, __LINE__);
                return;
            }
        }
        QVERIFY(process.waitForFinished(10'000));

        QVERIFY(!result.isEmpty());
        QVERIFY(result != payload); // the helper must translate, not echo the request
    }

    void managerTracksInstalledModels()
    {
        QTemporaryDir dir;
        AppSettings settings(dir.filePath(QStringLiteral("s.ini")));
        const QString userDir = dir.filePath(QStringLiteral("models"));
        ModelManager models(&settings, dir.path(), userDir, {});
        QCOMPARE(models.dataDirectory(), dir.path());
        models.loadCatalog(tinyCatalog());

        QVERIFY(!models.isInstalled(QStringLiteral("tiny-model")));
        QCOMPARE(models.status(QStringLiteral("tiny-model")), QStringLiteral("notInstalled"));
        QVERIFY(models.activeModelId(Capability::SpeechToText).isEmpty());

        QVERIFY(writeFile(userDir + QStringLiteral("/tiny-model/tiny.bin"), "hello"));
        QVERIFY(models.isInstalled(QStringLiteral("tiny-model")));
        QCOMPARE(models.activeModelId(Capability::SpeechToText), QStringLiteral("tiny-model"));

        QSignalSpy changed(&models, &ModelManager::activeModelChanged);
        models.remove(QStringLiteral("tiny-model"));
        QVERIFY(!models.isInstalled(QStringLiteral("tiny-model")));
        QCOMPARE(changed.size(), 1);
    }

    void managerFallsBackOnStaleSelection()
    {
        // A saved selection that is no longer in the catalog (Hy-MT2 was retired) must fall
        // back to an installed model without downloading anything or deleting user files.
        QTemporaryDir dir;
        AppSettings settings(dir.filePath(QStringLiteral("s.ini")));
        const QString userDir = dir.filePath(QStringLiteral("models"));
        ModelManager models(&settings, dir.path(), userDir, {});

        // Files installed by an older version of Ducktor: the retired model and its
        // replacements.
        QVERIFY(writeFile(userDir + QStringLiteral("/hy-mt2-7b-q4km/Hy-MT2-7B-Q4_K_M.gguf"), "hello"));
        QVERIFY(writeFile(userDir + QStringLiteral("/hy-mt3-7b-q4km/Hy-MT3-7B-Q4_K_M.gguf"), "hello"));
        QVERIFY(writeFile(userDir + QStringLiteral("/index-translate-2b-q4km/Index-Translate-2B.Q4_K_M.gguf"),
                          "hello"));

        // The previous version of Ducktor saved the now-retired model as the active one.
        settings.setValue(QStringLiteral("models/active/translation"), QStringLiteral("hy-mt2-7b-q4km"));
        models.loadCatalog(readTestData("stale_selection_catalog.json"));

        // The stale selection resolves to the installed recommended model; nothing is
        // downloaded or deleted because of it.
        QVERIFY(!models.isInstalled(QStringLiteral("hy-mt2-7b-q4km")));
        QCOMPARE(models.activeModelId(Capability::Translation), QStringLiteral("hy-mt3-7b-q4km"));
        QCOMPARE(models.selectedModel(Capability::Translation), QStringLiteral("hy-mt3-7b-q4km"));
        QVERIFY(!models.downloading());
        QVERIFY(QFileInfo::exists(userDir + QStringLiteral("/hy-mt2-7b-q4km/Hy-MT2-7B-Q4_K_M.gguf")));

        // Selecting another installed model still works, and the retired files stay.
        models.selectModel(Capability::Translation, QStringLiteral("index-translate-2b-q4km"));
        QCOMPARE(models.activeModelId(Capability::Translation), QStringLiteral("index-translate-2b-q4km"));
        QVERIFY(QFileInfo::exists(userDir + QStringLiteral("/hy-mt2-7b-q4km/Hy-MT2-7B-Q4_K_M.gguf")));

        // Restarting with the same settings and files keeps the new selection.
        AppSettings reloaded(dir.filePath(QStringLiteral("s.ini")));
        ModelManager restarted(&reloaded, dir.path(), userDir, {});
        restarted.loadCatalog(readTestData("stale_selection_catalog.json"));
        QCOMPARE(restarted.activeModelId(Capability::Translation), QStringLiteral("index-translate-2b-q4km"));
    }

    void managerSelectsVoiceGender()
    {
        QStringList warnings;
        QCOMPARE(ModelCatalog::parse(readTestData("voice_catalog.json"), &warnings).size(), 1);
        QCOMPARE(warnings.size(), 1);

        QTemporaryDir dir;
        AppSettings settings(dir.filePath(QStringLiteral("s.ini")));
        const QString userDir = dir.filePath(QStringLiteral("models"));
        ModelManager models(&settings, dir.path(), userDir, {});
        models.loadCatalog(readTestData("voice_catalog.json"));
        const QString id = QStringLiteral("two-voices");
        QVERIFY(models.voiceFor(QStringLiteral("es")).isEmpty());

        QVERIFY(writeFile(userDir + QStringLiteral("/two-voices/two.onnx"), "hello"));
        QCOMPARE(models.voiceFor(QStringLiteral("es")), id);
        models.selectVoice(QStringLiteral("es"), id, QStringLiteral("male"));
        QCOMPARE(models.voiceGender(QStringLiteral("es")), QStringLiteral("male"));
        QCOMPARE(models.voiceSpeaker(QStringLiteral("es")), 0);
        models.selectVoice(QStringLiteral("es"), id, QStringLiteral("female"));
        QCOMPARE(models.voiceSpeaker(QStringLiteral("es")), 1);
        QVERIFY(models.isVoiceActive(QStringLiteral("es"), id, QStringLiteral("female")));
        QVERIFY(!models.isVoiceActive(QStringLiteral("es"), id, QStringLiteral("male")));
        QCOMPARE(models.voiceTable()->rowCount(), 1);
    }

    void managerImportsOnlyMatchingFiles()
    {
        QTemporaryDir dir;
        AppSettings settings(dir.filePath(QStringLiteral("s.ini")));
        ModelManager models(&settings, dir.path(), dir.filePath(QStringLiteral("models")), {});
        models.loadCatalog(tinyCatalog());

        const QString wrong = dir.filePath(QStringLiteral("wrong.bin"));
        QVERIFY(writeFile(wrong, "HELLO"));
        QSignalSpy messages(&models, &ModelManager::message);
        models.importFile(QUrl::fromLocalFile(wrong));
        QTRY_VERIFY(!models.importing());
        QVERIFY(!models.isInstalled(QStringLiteral("tiny-model")));

        const QString right = dir.filePath(QStringLiteral("right.bin"));
        QVERIFY(writeFile(right, "hello"));
        models.importFile(QUrl::fromLocalFile(right));
        QTRY_VERIFY(!models.importing());
        QVERIFY(models.isInstalled(QStringLiteral("tiny-model")));
        QCOMPARE(messages.size(), 2);
    }

    void announcementParsesAndLocalizes()
    {
        const QByteArray json = readTestData("announcement.json");
        QVERIFY(!json.isEmpty());

        QTemporaryDir dir;
        AppSettings settings(dir.filePath(QStringLiteral("s.ini")));
        QLocale::setDefault(QLocale("en"));
        Announcement announcement(&settings, json);
        QVERIFY(announcement.available());
        QCOMPARE(announcement.id(), QStringLiteral("test-announcement"));
        QCOMPARE(announcement.title(), QStringLiteral("Hello (en)"));
        QCOMPARE(announcement.body(), QStringLiteral("Body in English"));
        QVERIFY(announcement.unseen());

        QLocale::setDefault(QLocale("es"));
        announcement.relocalize();
        QCOMPARE(announcement.title(), QStringLiteral("Hola (es)"));
        QCOMPARE(announcement.body(), QStringLiteral("Cuerpo en español"));
    }

    void announcementFallsBackToEnglish()
    {
        const QByteArray json = readTestData("announcement.json");
        QTemporaryDir dir;
        AppSettings settings(dir.filePath(QStringLiteral("s.ini")));
        QLocale::setDefault(QLocale("de")); // not present in the test file
        Announcement announcement(&settings, json);
        QVERIFY(announcement.available());
        QCOMPARE(announcement.title(), QStringLiteral("Hello (en)"));
    }

    void announcementAcceptsPlainText()
    {
        const QByteArray json = R"({"id":"plain","title":"Only title","body":"Only body"})";
        QTemporaryDir dir;
        AppSettings settings(dir.filePath(QStringLiteral("s.ini")));
        QLocale::setDefault(QLocale("en"));
        Announcement announcement(&settings, json);
        QVERIFY(announcement.available());
        QCOMPARE(announcement.title(), QStringLiteral("Only title"));
        QCOMPARE(announcement.body(), QStringLiteral("Only body"));
    }

    void announcementRejectsInvalidData()
    {
        const QByteArray invalid[] = {
            QByteArray(),
            QByteArray("not json"),
            R"({"title":{"en":"t"},"body":{"en":"b"}})",
            R"({"id":"","title":{"en":"t"},"body":{"en":"b"}})",
            R"({"id":"test-announcement","title":{"en":"t"},"body":{"en":"b"},"url":"file://x"})",
            R"({"id":"test-announcement","title":{"en":"t"},"body":{"en":"b"},"urlLabel":{"en":"l"}})",
            R"js({"id":"test-announcement","title":{"en":"t"},"body":{"en":"b"},"url":"javascript:alert(1)","urlLabel":{"en":"l"}})js",
            R"({"id":"test-announcement","title":{"en":"t"},"body":{"en":"b"},"image":"//etc/passwd"})",
            R"({"id":"test-announcement","title":{"en":"t"},"body":{"en":"b"},"image":"icons/../../etc/passwd"})",
            R"({"id":"test-announcement","title":{"en":"t"},"body":{"en":"b"},"image":"icons/logo.png"})",
        };
        for (const QByteArray& json : invalid) {
            QTemporaryDir dir;
            AppSettings settings(dir.filePath(QStringLiteral("s.ini")));
            Announcement announcement(&settings, json);
            QVERIFY2(!announcement.available(), qPrintable(json));
        }
    }

    void announcementPersistsAcknowledgement()
    {
        qApp->setApplicationVersion(QStringLiteral("1.2.3"));
        const QByteArray json = readTestData("announcement.json");
        const QString ini = QTemporaryDir().filePath(QStringLiteral("s.ini"));
        AppSettings settings(ini);
        QLocale::setDefault(QLocale("en"));
        Announcement announcement(&settings, json);
        QVERIFY(announcement.unseen());

        announcement.acknowledge();
        QVERIFY(!announcement.unseen());
        QCOMPARE(settings.value(QStringLiteral("ui/lastSeenAnnouncement")), QStringLiteral("test-announcement@1.2.3"));
        QVERIFY(readRawIni(ini).contains("lastSeenAnnouncement"));

        // A new instance over the same settings file keeps the acknowledgement.
        AppSettings reloaded(ini);
        Announcement reloadedAnnouncement(&reloaded, json);
        QVERIFY(!reloadedAnnouncement.unseen());

        // A different id is unseen again.
        const QByteArray other = R"({"id":"other-id","title":{"en":"t"},"body":{"en":"b"}})";
        Announcement otherAnnouncement(&reloaded, other);
        QVERIFY(otherAnnouncement.unseen());
    }

    void announcementReappearsInNewVersion()
    {
        const QByteArray json = readTestData("announcement.json");
        const QString ini = QTemporaryDir().filePath(QStringLiteral("s.ini"));
        QLocale::setDefault(QLocale("en"));

        qApp->setApplicationVersion(QStringLiteral("1.0.0"));
        AppSettings settings(ini);
        Announcement announcement(&settings, json);
        QVERIFY(announcement.unseen());
        announcement.acknowledge();
        QVERIFY(!announcement.unseen());
        QCOMPARE(settings.value(QStringLiteral("ui/lastSeenAnnouncement")), QStringLiteral("test-announcement@1.0.0"));

        // A new version shows the announcement again on its first launch.
        qApp->setApplicationVersion(QStringLiteral("1.1.0"));
        AppSettings reloaded(ini);
        Announcement newer(&reloaded, json);
        QVERIFY(newer.unseen());
        newer.acknowledge();
        QVERIFY(readRawIni(ini).contains("test-announcement@1.1.0"));
    }

    void bundledAnnouncementIsValid()
    {
        QFile file(QStringLiteral(DUCKTOR_SOURCE_DIR "/resources/announcement.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray json = file.readAll();
        QTemporaryDir dir;
        AppSettings settings(dir.filePath(QStringLiteral("s.ini")));
        QLocale::setDefault(QLocale("en"));
        Announcement announcement(&settings, json);
        QVERIFY2(announcement.available(), qPrintable(json));
        QCOMPARE(announcement.id(), QStringLiteral("welcome-window-4"));
        QCOMPARE(announcement.title(), QStringLiteral("Ducktor"));
        QVERIFY(!announcement.body().isEmpty());
        QCOMPARE(announcement.image(), QStringLiteral("icons/ducktor.svg"));
    }

    void announcementTogglesVisibility()
    {
        const QByteArray json = readTestData("announcement.json");
        const QString ini = QTemporaryDir().filePath(QStringLiteral("s.ini"));
        AppSettings settings(ini);
        QLocale::setDefault(QLocale("en"));
        Announcement announcement(&settings, json);
        QVERIFY(announcement.unseen());

        // Acknowledging hides it; the inverse action shows it again on the next launch.
        announcement.acknowledge();
        QVERIFY(!announcement.unseen());
        QVERIFY(readRawIni(ini).contains("lastSeenAnnouncement"));
        announcement.showOnNextLaunch();
        QVERIFY(announcement.unseen());
        QVERIFY(!readRawIni(ini).contains("lastSeenAnnouncement"));

        // The reset is persisted, so a new instance over the same file is unseen again.
        AppSettings reloaded(ini);
        Announcement reloadedAnnouncement(&reloaded, json);
        QVERIFY(reloadedAnnouncement.unseen());

        // Calling it while already unseen is a no-op.
        announcement.showOnNextLaunch();
        QVERIFY(announcement.unseen());
    }

    void resamplerKeepsDuration()
    {
        std::vector<float> input(48000);
        for (std::size_t i = 0; i < input.size(); ++i)
            input[i] = float(std::sin(double(i) * 0.01));
        AudioDsp::LinearResampler resampler(48000, 16000);
        std::vector<float> output;
        for (std::size_t i = 0; i < input.size(); i += 480)
            resampler.process(input.data() + i, 480, output);
        QVERIFY(std::abs(int(output.size()) - 16000) <= 2);
    }

    void monoConversionAndSilence()
    {
        QAudioFormat format;
        format.setSampleRate(16000);
        format.setChannelCount(2);
        format.setSampleFormat(QAudioFormat::Int16);
        QByteArray pcm(8, '\0');
        qToLittleEndian<qint16>(16384, pcm.data());
        qToLittleEndian<qint16>(-16384, pcm.data() + 2);
        qToLittleEndian<qint16>(16384, pcm.data() + 4);
        qToLittleEndian<qint16>(16384, pcm.data() + 6);
        std::vector<float> mono;
        AudioDsp::appendMono(pcm.constData(), pcm.size(), format, mono);
        QCOMPARE(mono.size(), std::size_t(2));
        QVERIFY(std::abs(mono[0]) < 1e-6f);
        QVERIFY(std::abs(mono[1] - 0.5f) < 1e-6f);

        QVERIFY(AudioDsp::isProbablySilence(std::vector<float>(16000, 0.0f)));
        std::vector<float> tone(16000);
        for (std::size_t i = 0; i < tone.size(); ++i)
            tone[i] = 0.3f * float(std::sin(double(i) * 0.1));
        QVERIFY(!AudioDsp::isProbablySilence(tone));
    }
};

QTEST_GUILESS_MAIN(TestCore)
#include "tst_core.moc"
