#include "../src/imagedocument.h"

#include <QTemporaryDir>
#include <QTest>
#include <memory>

class ImageDocumentTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void savingConsumesPendingLoadAndTransform()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto input = directory.filePath(QStringLiteral("input.png"));
        const auto output = directory.filePath(QStringLiteral("output.png"));
        QImage original(96, 48, QImage::Format_RGB32);
        original.fill(Qt::red);
        QVERIFY(original.save(input));
        ImageDocument document;
        document.setPath(QUrl::fromLocalFile(input));
        document.rotate(90);
        QVERIFY(document.edited());
        QVERIFY(document.saveAs(QUrl::fromLocalFile(output)));
        QCOMPARE(QImage(output).size(), QSize(48, 96));
        QVERIFY(!document.edited());
        QVERIFY(!document.canUndo());
        QCOMPARE(document.retainedImageBytes(), qint64(document.image().sizeInBytes()));
        QCoreApplication::processEvents();
        QCOMPARE(document.image().size(), QSize(48, 96));
        QVERIFY(!document.canUndo());
    }

    void latestSliderValueHasAConsistentUndoHistory()
    {
        QTemporaryDir directory;
        const auto input = directory.filePath(QStringLiteral("input.png"));
        QImage original(96, 48, QImage::Format_RGB32);
        original.fill(QColor(80, 100, 120));
        QVERIFY(original.save(input));
        ImageDocument document;
        document.setPath(QUrl::fromLocalFile(input));
        QTRY_VERIFY(!document.image().isNull());
        document.adjustExposure(10);
        document.adjustExposure(20);
        document.adjustExposure(30);
        document.undo();
        QCOMPARE(document.exposure(), 10);
        QVERIFY(document.canRedo());
        document.undo();
        QCOMPARE(document.exposure(), 0);
        QVERIFY(!document.canUndo());
    }

    void changingPathDiscardsTheOldTransform()
    {
        QTemporaryDir directory;
        const auto first = directory.filePath(QStringLiteral("first.png"));
        const auto second = directory.filePath(QStringLiteral("second.png"));
        QImage image(128, 64, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(first));
        image.fill(Qt::blue);
        QVERIFY(image.save(second));
        ImageDocument document;
        document.setPath(QUrl::fromLocalFile(first));
        QTRY_VERIFY(!document.image().isNull());
        document.transform(0, 20);
        document.setPath(QUrl::fromLocalFile(second));
        document.applyChanges();
        QCOMPARE(document.image().size(), image.size());
        QCOMPARE(document.image().pixelColor(0, 0), QColor(Qt::blue));
        QVERIFY(!document.canUndo());
        QCoreApplication::processEvents();
        QCOMPARE(document.image().pixelColor(0, 0), QColor(Qt::blue));
    }

    void cancelingPendingEditsKeepsTheFileLoad()
    {
        QTemporaryDir directory;
        const auto input = directory.filePath(QStringLiteral("input.png"));
        QImage image(96, 48, QImage::Format_RGB32);
        image.fill(Qt::green);
        QVERIFY(image.save(input));
        ImageDocument document;
        document.setPath(QUrl::fromLocalFile(input));
        document.adjustExposure(20);
        document.cancel();
        document.applyChanges();
        QCOMPARE(document.image().pixelColor(0, 0), QColor(Qt::green));
        QVERIFY(!document.edited());
        QVERIFY(!document.canUndo());
    }

    void queuedNoOpPublishesItsCleanState()
    {
        QTemporaryDir directory;
        const auto input = directory.filePath(QStringLiteral("input.png"));
        QImage image(96, 48, QImage::Format_RGB32);
        image.fill(Qt::green);
        QVERIFY(image.save(input));
        ImageDocument document;
        document.setPath(QUrl::fromLocalFile(input));
        document.adjustExposure(0);
        bool notifiedClean = false;
        connect(&document, &ImageDocument::editedChanged, &document, [&]() {
            if (!document.edited())
                notifiedClean = true;
        });
        QTRY_VERIFY(notifiedClean);
        QVERIFY(!document.canUndo());
    }

    void closingADocumentDoesNotRetainItsCallbacks()
    {
        QTemporaryDir directory;
        const auto input = directory.filePath(QStringLiteral("input.png"));
        QImage image(512, 256, QImage::Format_RGB32);
        image.fill(Qt::green);
        QVERIFY(image.save(input));
        auto document = std::make_unique<ImageDocument>();
        document->setPath(QUrl::fromLocalFile(input));
        QTRY_VERIFY(!document->image().isNull());
        document->transform(0, 20);
        document.reset();
        ImageDocument next;
        next.setPath(QUrl::fromLocalFile(input));
        QTRY_VERIFY(!next.image().isNull());
        QCOMPARE(next.image().size(), image.size());
    }
};

QTEST_GUILESS_MAIN(ImageDocumentTest)
#include "imagedocumenttest.moc"
