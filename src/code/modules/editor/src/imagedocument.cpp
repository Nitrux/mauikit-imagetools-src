/*
 * SPDX-FileCopyrightText: (C) 2020 Carl Schwan <carl@carlschwan.eu>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "imagedocument.h"

#include "commands/mirrorcommand.h"
#include "commands/resizecommand.h"
#include "commands/cropcommand.h"
#include "commands/rotatecommand.h"
#include "commands/transformcommand.h"
#include <QDebug>
#include <QImageReader>
#include <QPainter>
#include <QFutureWatcher>
#include <QtConcurrent>
#include <QtMath>
#include <utility>

ImageDocument::ImageDocument(QObject *parent)
    : QObject(parent)
{
    QImageReader::setAllocationLimit(2000);
    connect(this, &ImageDocument::imageChanged, this, &ImageDocument::retainedImageBytesChanged);
    connect(this, &ImageDocument::changesAppliedChanged, this, &ImageDocument::retainedImageBytesChanged);
    connect(this, &ImageDocument::canUndoChanged, this, &ImageDocument::retainedImageBytesChanged);
    connect(this, &ImageDocument::canRedoChanged, this, &ImageDocument::retainedImageBytesChanged);

    m_changesApplied = true;
    m_changesSaved = true;

    connect(this, &ImageDocument::pathChanged, this, [this](const QUrl &url) {
        m_publishCommand = {};
        m_pendingEdits.clear();
        clearUndoStack();
        clearRedoStack();
        Q_UNUSED(url)
        if (m_imageLoadCancel)
            m_imageLoadCancel->store(true);
        m_image = {};
        m_originalImage = m_image;
        m_transformBaseImage = m_image;
        m_edited = false;
        m_changesApplied = true;
        m_changesSaved = true;

        Q_EMIT editedChanged();
        Q_EMIT imageChanged();
        Q_EMIT changesAppliedChanged();
        Q_EMIT changesSavedChanged();

        resetValues();
        m_imageLoadPending = true;
        startPendingImageLoad();
    });
}

ImageDocument::~ImageDocument()
{
    if (m_imageLoadCancel)
        m_imageLoadCancel->store(true);
    qDeleteAll(m_undos);
    qDeleteAll(m_redos);
}

void ImageDocument::startPendingImageLoad()
{
    if (m_imageLoadRunning || !m_imageLoadPending)
        return;
    m_imageLoadPending = false;
    m_imageLoadRunning = true;
    const auto path = m_path;
    const auto cancelled = std::make_shared<std::atomic_bool>(false);
    m_imageLoadCancel = cancelled;
    auto *watcher = new QFutureWatcher<QImage>(this);
    m_imageLoadWatcher = watcher;
    watcher->setProperty("sourcePath", path);
    connect(watcher, &QFutureWatcher<QImage>::finished, this, [this, watcher]() { finishImageLoad(watcher); });
    watcher->setFuture(QtConcurrent::run([path, cancelled]() {
        if (cancelled->load())
            return QImage{};
        return QImage(path.isLocalFile() ? path.toLocalFile() : path.toString());
    }));
}

void ImageDocument::finishImageLoad(QFutureWatcher<QImage> *watcher)
{
    if (watcher != m_imageLoadWatcher)
        return;
    const auto image = watcher->result();
    const auto path = watcher->property("sourcePath").toUrl();
    m_imageLoadWatcher = nullptr;
    watcher->setFuture(QFuture<QImage>());
    watcher->deleteLater();
    m_imageLoadRunning = false;
    if (!m_imageLoadCancel->load() && path == m_path)
    {
        m_image = image;
        m_originalImage = image;
        m_transformBaseImage = image;
        Q_EMIT imageChanged();
    }
    startPendingImageLoad();
    startNextEdit();
}

bool ImageDocument::hasPendingEdits() const
{
    return bool(m_publishCommand) || !m_pendingEdits.isEmpty() || m_publishingCommand;
}

void ImageDocument::notifyPendingEdits()
{
    Q_EMIT editedChanged();
    Q_EMIT changesAppliedChanged();
    Q_EMIT changesSavedChanged();
    Q_EMIT canUndoChanged();
    Q_EMIT canRedoChanged();
}

bool ImageDocument::queueEdit(const QString &key, std::function<void()> operation)
{
    if (m_dispatchingEdit)
    {
        m_dispatchingEdit = false;
        return false;
    }
    if (!m_commandWatcher && !m_imageLoadRunning && !m_imageLoadPending
        && m_pendingEdits.isEmpty() && !m_publishingCommand)
        return false;
    // Intermediate slider values that have not been displayed need one pending update.
    if (!key.isEmpty() && !m_pendingEdits.isEmpty() && m_pendingEdits.last().first == key)
        m_pendingEdits.last().second = std::move(operation);
    else
        m_pendingEdits.append(qMakePair(key, std::move(operation)));
    notifyPendingEdits();
    return true;
}

void ImageDocument::startNextEdit()
{
    bool dispatched = false;
    while (!m_commandWatcher && !m_imageLoadRunning && !m_imageLoadPending && !m_pendingEdits.isEmpty())
    {
        auto operation = m_pendingEdits.takeFirst().second;
        m_dispatchingEdit = true;
        dispatched = true;
        operation();
        m_dispatchingEdit = false;
    }
    if (dispatched && !m_commandWatcher)
        notifyPendingEdits();
}

void ImageDocument::runCommand(Command *command, QImage source,
                               std::function<bool(Command *, const QImage &)> publish,
                               bool premultiplied, bool identity)
{
    auto owner = std::make_shared<std::unique_ptr<Command>>(command);
    m_publishCommand = [owner, publish = std::move(publish)](const QImage &image) {
        if (publish(owner->get(), image))
            owner->release();
    };
    auto *watcher = new QFutureWatcher<QImage>(this);
    m_commandWatcher = watcher;
    connect(watcher, &QFutureWatcher<QImage>::finished, this, [this, watcher]() { finishCommand(watcher); });
    watcher->setFuture(QtConcurrent::run([owner, source = std::move(source), premultiplied, identity]() mutable {
        if (premultiplied)
            source = source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        return identity ? source : (*owner)->redo(source);
    }));
    notifyPendingEdits();
}

void ImageDocument::finishCommand(QFutureWatcher<QImage> *watcher)
{
    if (watcher != m_commandWatcher)
        return;
    const auto image = watcher->result();
    m_commandWatcher = nullptr;
    watcher->setFuture(QFuture<QImage>());
    watcher->deleteLater();
    auto publish = std::exchange(m_publishCommand, {});
    m_publishingCommand = true;
    if (publish)
        publish(image);
    m_publishingCommand = false;
    notifyPendingEdits();
    startNextEdit();
}

void ImageDocument::finishPendingEdits()
{
    // Preserve the synchronous save/undo contract: these operations consume the
    // most recent requested image, including any pending background transform.
    for (;;)
    {
        if (m_imageLoadWatcher)
        {
            auto *watcher = m_imageLoadWatcher;
            watcher->future().waitForFinished();
            finishImageLoad(watcher);
        }
        else if (m_commandWatcher)
        {
            auto *watcher = m_commandWatcher;
            watcher->future().waitForFinished();
            finishCommand(watcher);
        }
        else if (!m_pendingEdits.isEmpty())
            startNextEdit();
        else
            break;
    }
}

qint64 ImageDocument::retainedImageBytes() const
{
    QHash<quintptr, qint64> storage;
    const auto add = [&storage](const QImage &image) {
        if (!image.isNull())
            storage.insert(quintptr(image.constBits()), image.sizeInBytes());
    };
    add(m_image);
    add(m_originalImage);
    add(m_transformBaseImage);
    for (const auto &image : m_redoImages)
        add(image);
    for (const auto *command : m_undos)
        command->collectImageStorage(storage);
    for (const auto *command : m_redos)
        command->collectImageStorage(storage);
    qint64 total = 0;
    for (const auto bytes : storage)
        total += bytes;
    return total;
}

void ImageDocument::clearUndoStack()
{
    while (!m_undos.empty()) {
        delete m_undos.pop();
    }

    Q_EMIT canUndoChanged();
}

void ImageDocument::clearRedoStack()
{
    while (!m_redos.empty()) {
        delete m_redos.pop();
    }
    m_redoImages.clear();

    Q_EMIT canRedoChanged();
}

void ImageDocument::pushCommand(Command *command)
{
    m_undos.append(command);
    clearRedoStack();
    Q_EMIT canUndoChanged();
}

void ImageDocument::applyTrackedAdjustment(int &member, int value, const QString &key, const std::function<QImage(QImage &)> &transformation, const std::function<void()> &emitChanged)
{
    if (value == member) {
        return;
    }

    const int oldValue = member;
    member = value;

    const auto command = new TransformCommand(m_image, transformation, nullptr);
    tagAdjustmentState(command, key, oldValue, value);
    command->addProperty(QStringLiteral("adjustmentBaseImage"), m_originalImage);

    runCommand(command, m_originalImage, [this, emitChanged](Command *command, const QImage &image) {
        m_image = image;
        command->addProperty(QStringLiteral("adjustmentResultImage"), m_image);
        pushCommand(command);
        setEdited(true);
        emitChanged();
        Q_EMIT imageChanged();
        return true;
    });
}

void ImageDocument::tagAdjustmentState(Command *command, const QString &key, int oldValue, int newValue)
{
    command->addProperty(QStringLiteral("adjustmentKey"), key);
    command->addProperty(QStringLiteral("adjustmentOldValue"), oldValue);
    command->addProperty(QStringLiteral("adjustmentNewValue"), newValue);
}

void ImageDocument::restoreCommandState(Command *command, bool redoState)
{
    if (command->hasProperty(QStringLiteral("annotationBase"))) {
        m_transformBaseImage = redoState ? m_image : command->getPropertyValue(QStringLiteral("annotationBase")).value<QImage>();
        if (!redoState)
            m_originalImage = command->getPropertyValue(QStringLiteral("annotationOriginal")).value<QImage>();
    }
    if (command->hasProperty(QStringLiteral("transformMode"))) {
        const int mode = command->getPropertyValue(QStringLiteral("transformMode")).toInt();
        const QString valueKey = redoState ? QStringLiteral("transformNewValue") : QStringLiteral("transformOldValue");
        restoreTransformValue(mode, command->getPropertyValue(valueKey).toInt());
    }

    if (!command->hasProperty(QStringLiteral("adjustmentKey"))) {
        return;
    }

    const QString key = command->getPropertyValue(QStringLiteral("adjustmentKey")).toString();
    const QString valueKey = redoState ? QStringLiteral("adjustmentNewValue") : QStringLiteral("adjustmentOldValue");
    if (command->hasProperty(QStringLiteral("adjustmentBaseImage"))) {
        m_originalImage = command->getPropertyValue(QStringLiteral("adjustmentBaseImage")).value<QImage>();
    }
    restoreAdjustmentValue(key, command->getPropertyValue(valueKey).toInt());
}

void ImageDocument::restoreAdjustmentValue(const QString &key, int value)
{
    if (key == QLatin1String("exposure")) {
        m_exposure = value;
        Q_EMIT exposureChanged();
    } else if (key == QLatin1String("brilliance")) {
        m_brilliance = value;
        Q_EMIT brillianceChanged();
    } else if (key == QLatin1String("highlights")) {
        m_highlights = value;
        Q_EMIT highlightsChanged();
    } else if (key == QLatin1String("shadows")) {
        m_shadows = value;
        Q_EMIT shadowsChanged();
    } else if (key == QLatin1String("brightness")) {
        m_brightness = value;
        Q_EMIT brightnessChanged();
    } else if (key == QLatin1String("contrast")) {
        m_contrast = value;
        Q_EMIT contrastChanged();
    } else if (key == QLatin1String("blackPoint")) {
        m_blackPoint = value;
        Q_EMIT blackPointChanged();
    } else if (key == QLatin1String("saturation")) {
        m_saturation = value;
        Q_EMIT saturationChanged();
    } else if (key == QLatin1String("vibrance")) {
        m_vibrance = value;
        Q_EMIT vibranceChanged();
    } else if (key == QLatin1String("warmth")) {
        m_warmth = value;
        Q_EMIT warmthChanged();
    } else if (key == QLatin1String("tint")) {
        m_tint = value;
        Q_EMIT tintChanged();
    } else if (key == QLatin1String("sharpness")) {
        m_sharpness = value;
        Q_EMIT sharpnessChanged();
    } else if (key == QLatin1String("definition")) {
        m_definition = value;
        Q_EMIT definitionChanged();
    } else if (key == QLatin1String("noiseReduction")) {
        m_noiseReduction = value;
        Q_EMIT noiseReductionChanged();
    } else if (key == QLatin1String("vignette")) {
        m_vignette = value;
        Q_EMIT vignetteChanged();
    }
}

void ImageDocument::restoreTransformValue(int mode, int value)
{
    int *member = nullptr;
    void (ImageDocument::*changedSignal)() = nullptr;

    switch (mode) {
    case 0:
        member = &m_straighten;
        changedSignal = &ImageDocument::straightenChanged;
        break;
    case 1:
        member = &m_horizontal;
        changedSignal = &ImageDocument::horizontalChanged;
        break;
    case 2:
        member = &m_vertical;
        changedSignal = &ImageDocument::verticalChanged;
        break;
    default:
        return;
    }

    if (*member == value) {
        return;
    }

    *member = value;
    Q_EMIT (this->*changedSignal)();
}

void ImageDocument::cancel()
{
    m_publishCommand = {};
    m_pendingEdits.clear();
    notifyPendingEdits();
    while (!m_undos.empty()) {
        const auto command = m_undos.pop();
        if(m_undos.isEmpty())
            m_image = command->undo(m_image);
        delete command;
    }

    clearRedoStack();
    m_transformBaseImage = m_image;
    resetValues();
    setEdited(false);
    Q_EMIT imageChanged();
    Q_EMIT canUndoChanged();
}

QImage ImageDocument::image() const
{
    return m_image;
}

bool ImageDocument::edited() const
{
    return m_edited || hasPendingEdits();
}

void ImageDocument::undo()
{
    finishPendingEdits();
    if(m_undos.empty())
    {
        return;
    }

    const auto command = m_undos.pop();
    m_redoImages.append(m_image);
    m_image = command->undo();
    m_originalImage = m_image;
    m_redos.append(command);
    restoreCommandState(command, false);
    Q_EMIT imageChanged();
    Q_EMIT canUndoChanged();
    Q_EMIT canRedoChanged();
    if (m_undos.empty()) {
        setEdited(false);
    }
}

void ImageDocument::redo()
{
    finishPendingEdits();
    if (m_redos.empty())
    {
        return;
    }

    const auto command = m_redos.pop();
    if (m_redoImages.empty())
    {
        m_undos.append(command);
        Q_EMIT canUndoChanged();
        Q_EMIT canRedoChanged();
        return;
    }

    m_image = m_redoImages.pop();
    m_originalImage = m_image;
    m_undos.append(command);
    restoreCommandState(command, true);
    setEdited(true);
    Q_EMIT imageChanged();
    Q_EMIT canUndoChanged();
    Q_EMIT canRedoChanged();
}

void ImageDocument::resize(int width, int height)
{
    if (queueEdit(QString(), [this, width, height]() { resize(width, height); }))
        return;

    const auto command = new ResizeCommand(QSize(width, height));
    runCommand(command, m_image, [this](Command *command, const QImage &image) {
        m_image = image;
        pushCommand(command);
        setEdited(true);
        Q_EMIT imageChanged();
        return true;
    });
}

void ImageDocument::crop(int x, int y, int width, int height)
{
    if (queueEdit(QString(), [this, x, y, width, height]() { crop(x, y, width, height); }))
        return;

    const QRect area = QRect(x, y, width, height).intersected(m_image.rect());
    if (area.isEmpty() || area == m_image.rect()) {
        return;
    }

    const auto command = new CropCommand(area);
    runCommand(command, m_image, [this](Command *command, const QImage &image) {
        m_image = image;
        pushCommand(command);
        setEdited(true);
        Q_EMIT imageChanged();
        return true;
    });
}

void ImageDocument::transform(int mode, int angle)
{
    if (queueEdit(QStringLiteral("transform-%1").arg(mode), [this, mode, angle]() { transform(mode, angle); }))
        return;

    const int requestedAngle = angle;
    const char *modeName = "Unknown";
    int *transformValue = nullptr;
    int targetStraighten = m_straighten;
    int targetHorizontal = m_horizontal;
    int targetVertical = m_vertical;

    switch (mode) {
    case 0:
        modeName = "Straighten";
        transformValue = &targetStraighten;
        break;
    case 1:
        modeName = "Horizontal";
        transformValue = &targetHorizontal;
        break;
    case 2:
        modeName = "Vertical";
        transformValue = &targetVertical;
        break;
    default:
        qWarning() << "[ImageDocument::transform] rejected unknown mode:" << mode;
        return;
    }

    qDebug() << "[ImageDocument::transform] request"
             << "mode=" << modeName
             << "(" << mode << ")"
             << "angle=" << requestedAngle
             << "current=" << (mode == 0 ? m_straighten : (mode == 1 ? m_horizontal : m_vertical))
             << "image=" << m_image.size()
             << "base=" << m_transformBaseImage.size()
             << "allocationLimitMB=" << QImageReader::allocationLimit();

    if (m_image.isNull() || m_transformBaseImage.isNull()) {
        qWarning() << "[ImageDocument::transform] rejected null input or transform base image";
        return;
    }

    angle = qBound(-45, angle, 45);
    if (angle != requestedAngle) {
        qWarning() << "[ImageDocument::transform] clamped angle from" << requestedAngle << "to" << angle;
    }

    const int oldValue = *transformValue;
    *transformValue = angle;

    QTransform transform;
    transform.rotate(targetStraighten);
    transform.shear(qTan(qDegreesToRadians(static_cast<qreal>(targetHorizontal))),
                    qTan(qDegreesToRadians(static_cast<qreal>(targetVertical))));

    const QRect transformedBounds = transform.mapRect(m_transformBaseImage.rect());
    const qint64 transformedPixels = static_cast<qint64>(transformedBounds.width())
        * static_cast<qint64>(transformedBounds.height());
    constexpr qint64 maximumTransformPixels = 250000000;
    qDebug() << "[ImageDocument::transform] target=" << targetStraighten
             << targetHorizontal << targetVertical
             << "bounds=" << transformedBounds
             << "pixels=" << transformedPixels
             << "matrix=" << transform;

    if (transformedBounds.isEmpty()
        || transformedBounds.width() > 32768
        || transformedBounds.height() > 32768
        || transformedPixels > maximumTransformPixels) {
        qWarning() << "[ImageDocument::transform] rejected unsafe output bounds";
        *transformValue = oldValue;
        return;
    }

    const auto command = new TransformCommand(m_image, [transform](QImage &ref) {
        return ref.transformed(transform, Qt::SmoothTransformation);
    });
    const bool identity = targetStraighten == 0 && targetHorizontal == 0 && targetVertical == 0;
    runCommand(command, m_transformBaseImage, [this, mode, oldValue, angle](Command *command, const QImage &image) {
        if (image.isNull())
        {
            qWarning() << "[ImageDocument::transform] transform returned a null image";
            return false;
        }
        command->addProperty(QStringLiteral("transformMode"), mode);
        command->addProperty(QStringLiteral("transformOldValue"), oldValue);
        command->addProperty(QStringLiteral("transformNewValue"), angle);
        m_image = image;
        restoreTransformValue(mode, angle);
        pushCommand(command);
        setEdited(true);
        Q_EMIT imageChanged();
        return true;
    }, true, identity);
}

void ImageDocument::annotate(const QPainterPath &path, const QColor &color)
{
    if (path.isEmpty() || m_image.isNull())
        return;
    if (queueEdit(QString(), [this, path, color]() { annotate(path, color); }))
        return;

    auto *command = new TransformCommand(m_image, [path, color](QImage &source) {
        auto result = source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QPainter painter(&result);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.fillPath(path, color);
        painter.end();
        return result;
    }, nullptr);
    command->addProperty(QStringLiteral("annotationBase"), m_transformBaseImage);
    command->addProperty(QStringLiteral("annotationOriginal"), m_originalImage);
    runCommand(command, m_image, [this](Command *command, const QImage &image) {
        m_image = m_originalImage = m_transformBaseImage = image;
        pushCommand(command);
        setEdited(true);
        Q_EMIT imageChanged();
        return true;
    });
}

void ImageDocument::mirror(bool horizontal, bool vertical)
{
    if (queueEdit(QString(), [this, horizontal, vertical]() { mirror(horizontal, vertical); }))
        return;

    const auto command = new MirrorCommand(horizontal, vertical);
    runCommand(command, m_image, [this](Command *command, const QImage &image) {
        m_image = image;

        pushCommand(command);
        setEdited(true);
        Q_EMIT imageChanged();
        return true;
    });
}

void ImageDocument::rotate(int angle)
{
    if (queueEdit(QString(), [this, angle]() { rotate(angle); }))
        return;

    QTransform transform;
    transform.rotate(angle);
    const auto command = new RotateCommand(transform);
    runCommand(command, m_image, [this](Command *command, const QImage &image) {
        m_image = image;
        pushCommand(command);
        setEdited(true);
        Q_EMIT imageChanged();
        return true;
    });
}

void ImageDocument::setEdited(bool value)
{
    m_changesApplied = !value;
    Q_EMIT changesAppliedChanged();

    m_changesSaved = !value;
    Q_EMIT changesSavedChanged();

    if (m_edited == value) {
        return;
    }
    m_edited = value;
    Q_EMIT editedChanged();
}

bool ImageDocument::save()
{
    applyChanges();

    const bool saved = m_originalImage.save(m_path.isLocalFile() ? m_path.toLocalFile() : m_path.toString());
    if (saved) {
        m_changesSaved = true;
        Q_EMIT changesSavedChanged();
        clearUndoStack();
        clearRedoStack();
        setEdited(false);
    }

    return saved;
}

bool ImageDocument::saveAs(const QUrl &location)
{
    applyChanges();

    const bool saved = m_originalImage.save(location.isLocalFile() ? location.toLocalFile() : location.toString());
    if (saved) {
        m_changesSaved = true;
        Q_EMIT changesSavedChanged();
        clearUndoStack();
        clearRedoStack();
        setEdited(false);
    }

    return saved;
}

void ImageDocument::adjustExposure(int value)
{
    if (queueEdit(QStringLiteral("adjustExposure"), [this, value]() { adjustExposure(value); }))
        return;

    applyTrackedAdjustment(m_exposure, value, QStringLiteral("exposure"), [val = value](QImage &ref) -> QImage {
        return Trans::adjustExposure(ref, val);
    }, [this]() {
        Q_EMIT exposureChanged();
    });
}

void ImageDocument::adjustBrilliance(int value)
{
    if (queueEdit(QStringLiteral("adjustBrilliance"), [this, value]() { adjustBrilliance(value); }))
        return;

    applyTrackedAdjustment(m_brilliance, value, QStringLiteral("brilliance"), [val = value](QImage &ref) -> QImage {
        return Trans::adjustBrilliance(ref, val);
    }, [this]() {
        Q_EMIT brillianceChanged();
    });
}

void ImageDocument::adjustHighlights(int value)
{
    if (queueEdit(QStringLiteral("adjustHighlights"), [this, value]() { adjustHighlights(value); }))
        return;

    applyTrackedAdjustment(m_highlights, value, QStringLiteral("highlights"), [val = value](QImage &ref) -> QImage {
        return Trans::adjustHighlights(ref, val);
    }, [this]() {
        Q_EMIT highlightsChanged();
    });
}

void ImageDocument::adjustShadows(int value)
{
    if (queueEdit(QStringLiteral("adjustShadows"), [this, value]() { adjustShadows(value); }))
        return;

    applyTrackedAdjustment(m_shadows, value, QStringLiteral("shadows"), [val = value](QImage &ref) -> QImage {
        return Trans::adjustShadows(ref, val);
    }, [this]() {
        Q_EMIT shadowsChanged();
    });
}

void ImageDocument::adjustBrightness(int value)
{
    if (queueEdit(QStringLiteral("adjustBrightness"), [this, value]() { adjustBrightness(value); }))
        return;

    applyTrackedAdjustment(m_brightness, value, QStringLiteral("brightness"), [val = value](QImage &ref) -> QImage {
        return Trans::adjustBrightness(ref, val);
    }, [this]() {
        Q_EMIT brightnessChanged();
    });
}

void ImageDocument::adjustContrast(int value)
{
    if (queueEdit(QStringLiteral("adjustContrast"), [this, value]() { adjustContrast(value); }))
        return;

    applyTrackedAdjustment(m_contrast, value, QStringLiteral("contrast"), [val = value](QImage &ref) -> QImage {
        return Trans::adjustContrast(ref, val);
    }, [this]() {
        Q_EMIT contrastChanged();
    });
}

void ImageDocument::adjustBlackPoint(int value)
{
    if (queueEdit(QStringLiteral("adjustBlackPoint"), [this, value]() { adjustBlackPoint(value); }))
        return;

    applyTrackedAdjustment(m_blackPoint, value, QStringLiteral("blackPoint"), [val = value](QImage &ref) -> QImage {
        return Trans::adjustBlackPoint(ref, val);
    }, [this]() {
        Q_EMIT blackPointChanged();
    });
}

void ImageDocument::adjustSaturation(int value)
{
    if (queueEdit(QStringLiteral("adjustSaturation"), [this, value]() { adjustSaturation(value); }))
        return;

    if (m_image.isGrayscale()) {
        return;
    }

    applyTrackedAdjustment(m_saturation, value, QStringLiteral("saturation"), [val = value](QImage &ref) -> QImage {
        return Trans::adjustSaturation(ref, val);
    }, [this]() {
        Q_EMIT saturationChanged();
    });
}

void ImageDocument::adjustVibrance(int value)
{
    if (queueEdit(QStringLiteral("adjustVibrance"), [this, value]() { adjustVibrance(value); }))
        return;

    if (m_image.isGrayscale()) {
        return;
    }

    applyTrackedAdjustment(m_vibrance, value, QStringLiteral("vibrance"), [val = value](QImage &ref) -> QImage {
        return Trans::adjustVibrance(ref, val);
    }, [this]() {
        Q_EMIT vibranceChanged();
    });
}

void ImageDocument::adjustWarmth(int value)
{
    if (queueEdit(QStringLiteral("adjustWarmth"), [this, value]() { adjustWarmth(value); }))
        return;

    applyTrackedAdjustment(m_warmth, value, QStringLiteral("warmth"), [val = value](QImage &ref) -> QImage {
        return Trans::adjustWarmth(ref, val);
    }, [this]() {
        Q_EMIT warmthChanged();
    });
}

void ImageDocument::adjustTint(int value)
{
    if (queueEdit(QStringLiteral("adjustTint"), [this, value]() { adjustTint(value); }))
        return;

    applyTrackedAdjustment(m_tint, value, QStringLiteral("tint"), [val = value](QImage &ref) -> QImage {
        return Trans::adjustTint(ref, val);
    }, [this]() {
        Q_EMIT tintChanged();
    });
}

void ImageDocument::adjustHue(int value)
{
    if (queueEdit(QStringLiteral("adjustHue"), [this, value]() { adjustHue(value); }))
        return;

    if(value == m_hue)
        return;

    if(m_image.isGrayscale())
        return;

    auto oldValue = m_hue;
    m_hue = value;

    auto transformation = [val = m_hue](QImage &ref) -> QImage
    {
        return Trans::adjustHue(ref, val);
    };

    auto undoCallback = [this, oldValue]()
    {
        this->m_hue = oldValue;
        Q_EMIT hueChanged();
    };

    const auto command = new TransformCommand(m_image, transformation, undoCallback);

    runCommand(command, m_originalImage, [this](Command *command, const QImage &image) {
        m_image = image;
        pushCommand(command);
        setEdited(true);
        Q_EMIT imageChanged();
        Q_EMIT hueChanged();
        return true;
    });
}

void ImageDocument::adjustGamma(int value)
{
    if (queueEdit(QStringLiteral("adjustGamma"), [this, value]() { adjustGamma(value); }))
        return;

    // if(m_image.isGrayscale())
    //     return;

    if(value == m_gamma)
        return;

    auto oldValue = m_gamma;
    m_gamma = value;

    auto transformation = [val = m_gamma](QImage &ref) -> QImage
    {
        return Trans::adjustGamma(ref, val);
    };

    auto undoCallback = [this, oldValue]()
    {
        this->m_gamma = oldValue;
        Q_EMIT gammaChanged();
    };

    const auto command = new TransformCommand(m_image, transformation, undoCallback);

    runCommand(command, m_originalImage, [this](Command *command, const QImage &image) {
        m_image = image;
        pushCommand(command);
        setEdited(true);
        Q_EMIT imageChanged();
        Q_EMIT gammaChanged();
        return true;
    });
}

void ImageDocument::adjustSharpness(int value)
{
    if (queueEdit(QStringLiteral("adjustSharpness"), [this, value]() { adjustSharpness(value); }))
        return;

    applyTrackedAdjustment(m_sharpness, value, QStringLiteral("sharpness"), [val = value](QImage &ref) -> QImage {
        return Trans::adjustSharpness(ref, val);
    }, [this]() {
        Q_EMIT sharpnessChanged();
    });
}

void ImageDocument::adjustDefinition(int value)
{
    if (queueEdit(QStringLiteral("adjustDefinition"), [this, value]() { adjustDefinition(value); }))
        return;

    applyTrackedAdjustment(m_definition, value, QStringLiteral("definition"), [val = value](QImage &ref) -> QImage {
        return Trans::adjustDefinition(ref, val);
    }, [this]() {
        Q_EMIT definitionChanged();
    });
}

void ImageDocument::adjustNoiseReduction(int value)
{
    if (queueEdit(QStringLiteral("adjustNoiseReduction"), [this, value]() { adjustNoiseReduction(value); }))
        return;

    applyTrackedAdjustment(m_noiseReduction, value, QStringLiteral("noiseReduction"), [val = value](QImage &ref) -> QImage {
        return Trans::adjustNoiseReduction(ref, val);
    }, [this]() {
        Q_EMIT noiseReductionChanged();
    });
}

void ImageDocument::adjustVignette(int value)
{
    if (queueEdit(QStringLiteral("adjustVignette"), [this, value]() { adjustVignette(value); }))
        return;

    applyTrackedAdjustment(m_vignette, value, QStringLiteral("vignette"), [val = value](QImage &ref) -> QImage {
        return Trans::adjustVignette(ref, val);
    }, [this]() {
        Q_EMIT vignetteChanged();
    });
}

void ImageDocument::adjustThreshold(int value)
{
    if (queueEdit(QStringLiteral("adjustThreshold"), [this, value]() { adjustThreshold(value); }))
        return;

    // if(m_image.isGrayscale())
    //     return;

    if(value == m_threshold)
        return;

    auto oldValue = m_threshold;
    m_threshold = value;

    auto transformation = [val = m_threshold](QImage &ref) -> QImage
    {
        return Trans::adjustThreshold(ref, val);
    };

    auto undoCallback = [this, oldValue]()
    {
        this->m_threshold = oldValue;
        Q_EMIT thresholdChanged();
    };

    const auto command = new TransformCommand(m_image, transformation, undoCallback);

    runCommand(command, m_originalImage, [this](Command *command, const QImage &image) {
        m_image = image;
        pushCommand(command);
        setEdited(true);
        Q_EMIT imageChanged();
        Q_EMIT thresholdChanged();
        return true;
    });
}

void ImageDocument::adjustGaussianBlur(int value)
{
    if (queueEdit(QStringLiteral("adjustGaussianBlur"), [this, value]() { adjustGaussianBlur(value); }))
        return;

    if(value == m_gaussianBlur)
        return;

    auto oldValue = m_gaussianBlur;
    m_gaussianBlur = value;
    auto transformation = [val = m_gaussianBlur](QImage &ref) -> QImage
    {
        return Trans::adjustGaussianBlur(ref, val);
    };

    auto undoCallback = [this, oldValue]()
    {
        this->m_gaussianBlur = oldValue;
        Q_EMIT gaussianBlurChanged();
    };

    const auto command = new TransformCommand(m_image, transformation, undoCallback);
    runCommand(command, m_originalImage, [this](Command *command, const QImage &image) {
        m_image = image;
        pushCommand(command);
        setEdited(true);
        Q_EMIT imageChanged();
        Q_EMIT gaussianBlurChanged();
        return true;
    });
}

void ImageDocument::toGray()
{
    if (queueEdit(QString(), [this]() { toGray(); }))
        return;

    const auto command = new TransformCommand(m_image, &Trans::toGray, nullptr);

    runCommand(command, m_originalImage, [this](Command *command, const QImage &image) {
        m_image = image;
        pushCommand(command);
        setEdited(true);
        Q_EMIT imageChanged();
        return true;
    });
}

void ImageDocument::toBW()
{
    if (queueEdit(QString(), [this]() { toBW(); }))
        return;

    const auto command = new TransformCommand(m_image, &Trans::toBlackAndWhite, nullptr);

    runCommand(command, m_originalImage, [this](Command *command, const QImage &image) {
        m_image = image;
        pushCommand(command);
        setEdited(true);
        Q_EMIT imageChanged();
        return true;
    });
}

void ImageDocument::addVignette()
{
    adjustVignette(55);
}

void ImageDocument::applyColorPreset(const QString &preset)
{
    if (queueEdit(QString(), [this, preset]() { applyColorPreset(preset); }))
        return;

    const auto presetKey = preset.trimmed().toLower();

    const std::function<QImage(QImage &)> transformation = [presetKey](QImage &ref) -> QImage
    {
        QImage image = ref;

        if (presetKey == QLatin1String("noir")) {
            return Trans::toGray(image);
        }

        if (presetKey == QLatin1String("mono")) {
            return Trans::toBlackAndWhite(image);
        }

        if (presetKey == QLatin1String("focus")) {
            return Trans::adjustVignette(image, 55);
        }

        if (presetKey == QLatin1String("luna")) {
            image = Trans::adjustExposure(image, 14);
            image = Trans::adjustShadows(image, 24);
            image = Trans::adjustSaturation(image, -18);
            image = Trans::adjustTint(image, 10);
            return Trans::adjustDefinition(image, 12);
        }

        if (presetKey == QLatin1String("valencia")) {
            image = Trans::adjustWarmth(image, 26);
            image = Trans::adjustSaturation(image, 12);
            image = Trans::adjustHighlights(image, 10);
            image = Trans::adjustContrast(image, -8);
            return Trans::adjustVignette(image, 14);
        }

        if (presetKey == QLatin1String("juno")) {
            image = Trans::adjustContrast(image, 16);
            image = Trans::adjustVibrance(image, 28);
            image = Trans::adjustWarmth(image, 8);
            image = Trans::adjustBlackPoint(image, 12);
            return Trans::adjustDefinition(image, 18);
        }

        if (presetKey == QLatin1String("gingham")) {
            image = Trans::adjustBrilliance(image, 12);
            image = Trans::adjustWarmth(image, 18);
            image = Trans::adjustSaturation(image, -22);
            image = Trans::adjustBlackPoint(image, -12);
            return Trans::adjustVignette(image, -8);
        }

        if (presetKey == QLatin1String("lark")) {
            image = Trans::adjustExposure(image, 10);
            image = Trans::adjustVibrance(image, 16);
            image = Trans::adjustWarmth(image, -12);
            image = Trans::adjustHighlights(image, 12);
            return Trans::adjustDefinition(image, 10);
        }

        if (presetKey == QLatin1String("aden")) {
            image = Trans::adjustWarmth(image, 14);
            image = Trans::adjustVibrance(image, -8);
            image = Trans::adjustHighlights(image, 18);
            image = Trans::adjustContrast(image, -16);
            return Trans::adjustVignette(image, -6);
        }

        return image;
    };

    const auto command = new TransformCommand(m_image, transformation, nullptr);
    runCommand(command, m_originalImage, [this](Command *command, const QImage &image) {
        m_image = image;
        pushCommand(command);
        setEdited(true);
        Q_EMIT imageChanged();
        return true;
    });
}

auto borderTrans(int thickness, const QColor &color, QImage &ref)
{
    return Trans::addBorder(ref, thickness, color);
}

void ImageDocument::addBorder(int thickness, const QColor &color)
{
    if (queueEdit(QString(), [this, thickness, color]() { addBorder(thickness, color); }))
        return;

    auto transformation = [thickness, color](QImage &ref) -> QImage
    {
        return Trans::addBorder(ref, thickness, color);
    };

    const auto command = new TransformCommand(m_image, transformation, nullptr);

    runCommand(command, m_originalImage, [this](Command *command, const QImage &image) {
        m_image = image;
        pushCommand(command);
        setEdited(true);
        Q_EMIT imageChanged();
        return true;
    });
}

void ImageDocument::applyChanges()
{
    finishPendingEdits();
    resetValues();

    m_originalImage = m_image;
    m_transformBaseImage = m_image;
    m_changesApplied = true;
    Q_EMIT changesAppliedChanged();
}

int ImageDocument::exposure() const
{
    return m_exposure;
}

int ImageDocument::brilliance() const
{
    return m_brilliance;
}

int ImageDocument::highlights() const
{
    return m_highlights;
}

int ImageDocument::shadows() const
{
    return m_shadows;
}

int ImageDocument::brightness() const
{
    return m_brightness;
}

int ImageDocument::contrast() const
{
    return m_contrast;
}

int ImageDocument::blackPoint() const
{
    return m_blackPoint;
}

int ImageDocument::saturation() const
{
    return m_saturation;
}

int ImageDocument::vibrance() const
{
    return m_vibrance;
}

int ImageDocument::warmth() const
{
    return m_warmth;
}

int ImageDocument::tint() const
{
    return m_tint;
}

int ImageDocument::hue() const
{
    return m_hue;
}

int ImageDocument::gamma() const
{
    return m_gamma;
}

int ImageDocument::sharpness() const
{
    return m_sharpness;
}

int ImageDocument::definition() const
{
    return m_definition;
}

int ImageDocument::noiseReduction() const
{
    return m_noiseReduction;
}

int ImageDocument::vignette() const
{
    return m_vignette;
}

int ImageDocument::threshold() const
{
    return m_threshold;
}

int ImageDocument::gaussianBlur() const
{
    return m_gaussianBlur;
}

int ImageDocument::straighten() const
{
    return m_straighten;
}

int ImageDocument::horizontal() const
{
    return m_horizontal;
}

int ImageDocument::vertical() const
{
    return m_vertical;
}

QUrl ImageDocument::path() const
{
    return m_path;
}

void ImageDocument::setPath(const QUrl &path)
{
    m_path = path;
    Q_EMIT pathChanged(path);
}

QRectF ImageDocument::area() const
{
    return m_area;
}

void ImageDocument::setArea(const QRectF &newArea)
{
    if (m_area == newArea)
        return;
    m_area = newArea;
    Q_EMIT areaChanged();
}

void ImageDocument::resetArea()
{
    setArea({}); // TODO: Adapt to use your actual default value
}

void ImageDocument::resetValues()
{
    m_exposure = 0;
    m_brilliance = 0;
    m_highlights = 0;
    m_shadows = 0;
    m_contrast = 0;
    m_brightness = 0;
    m_blackPoint = 0;
    m_saturation = 0;
    m_vibrance = 0;
    m_warmth = 0;
    m_tint = 0;
    m_hue = 0;
    m_gamma = 0;
    m_sharpness = 0;
    m_definition = 0;
    m_noiseReduction = 0;
    m_vignette = 0;
    m_threshold = 0;
    m_gaussianBlur = 0;
    m_straighten = 0;
    m_horizontal = 0;
    m_vertical = 0;
    Q_EMIT exposureChanged();
    Q_EMIT brillianceChanged();
    Q_EMIT highlightsChanged();
    Q_EMIT shadowsChanged();
    Q_EMIT hueChanged();
    Q_EMIT saturationChanged();
    Q_EMIT brightnessChanged();
    Q_EMIT contrastChanged();
    Q_EMIT blackPointChanged();
    Q_EMIT vibranceChanged();
    Q_EMIT warmthChanged();
    Q_EMIT tintChanged();
    Q_EMIT gammaChanged();
    Q_EMIT thresholdChanged();
    Q_EMIT sharpnessChanged();
    Q_EMIT definitionChanged();
    Q_EMIT noiseReductionChanged();
    Q_EMIT vignetteChanged();
    Q_EMIT gaussianBlurChanged();
    Q_EMIT straightenChanged();
    Q_EMIT horizontalChanged();
    Q_EMIT verticalChanged();
}

bool ImageDocument::changesApplied() const
{
    return m_changesApplied && !hasPendingEdits();
}

bool ImageDocument::changesSaved() const
{
    return m_changesSaved && !hasPendingEdits();
}

bool ImageDocument::canUndo() const
{
    return !m_undos.isEmpty() || hasPendingEdits();
}

bool ImageDocument::canRedo() const
{
    return !m_redos.isEmpty() && !hasPendingEdits();
}
