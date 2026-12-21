/*
 * SPDX-FileCopyrightText: (C) 2020 Carl Schwan <carl@carlschwan.eu>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <QImage>
#include <QObject>
#include <QStack>
#include <QFutureWatcher>
#include <QUrl>
#include <QColor>
#include <QPainterPath>
#include <functional>
#include <atomic>
#include <memory>
#include <QtQmlIntegration/qqmlintegration.h>

#include "commands/command.h"

/**
 * @brief An ImageDocument is the base class of the ImageEditor.
 *
 * This class handles various image manipulation and contains an undo stack to allow
 * reverting the last actions. This class does not display the image, use @c ImageItem
 * for this task.
 *
 * @code{.qml}
 * KQuickImageEditor.ImageDocument {
 *    id: imageDocument
 *    path: myModel.image
 * }
 *
 * Kirigami.Actions {
 *    iconName: "object-rotate-left"
 *    onTriggered: imageDocument.rotate(-90);
 * }
 *
 * KQuickImageEditor.ImageItem {
 *     image: imageDocument.image
 * }
 * @endcode
 */
class ImageDocument : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QUrl path READ path WRITE setPath NOTIFY pathChanged)
    Q_PROPERTY(QImage image READ image NOTIFY imageChanged)
    Q_PROPERTY(qint64 retainedImageBytes READ retainedImageBytes NOTIFY retainedImageBytesChanged)
    Q_PROPERTY(bool edited READ edited NOTIFY editedChanged)
    Q_PROPERTY(bool changesApplied READ changesApplied NOTIFY changesAppliedChanged)
    Q_PROPERTY(bool changesSaved READ changesSaved NOTIFY changesSavedChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY canUndoChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY canRedoChanged)
    Q_PROPERTY(int brightness READ brightness NOTIFY brightnessChanged FINAL)
    Q_PROPERTY(int contrast READ contrast NOTIFY contrastChanged FINAL)
    Q_PROPERTY(int saturation READ saturation NOTIFY saturationChanged FINAL)
    Q_PROPERTY(int exposure READ exposure NOTIFY exposureChanged FINAL)
    Q_PROPERTY(int brilliance READ brilliance NOTIFY brillianceChanged FINAL)
    Q_PROPERTY(int highlights READ highlights NOTIFY highlightsChanged FINAL)
    Q_PROPERTY(int shadows READ shadows NOTIFY shadowsChanged FINAL)
    Q_PROPERTY(int blackPoint READ blackPoint NOTIFY blackPointChanged FINAL)
    Q_PROPERTY(int vibrance READ vibrance NOTIFY vibranceChanged FINAL)
    Q_PROPERTY(int warmth READ warmth NOTIFY warmthChanged FINAL)
    Q_PROPERTY(int tint READ tint NOTIFY tintChanged FINAL)
    Q_PROPERTY(int hue READ hue NOTIFY hueChanged FINAL)
    Q_PROPERTY(int gamma READ gamma NOTIFY gammaChanged FINAL)
    Q_PROPERTY(int sharpness READ sharpness NOTIFY sharpnessChanged FINAL)
    Q_PROPERTY(int definition READ definition NOTIFY definitionChanged FINAL)
    Q_PROPERTY(int noiseReduction READ noiseReduction NOTIFY noiseReductionChanged FINAL)
    Q_PROPERTY(int vignette READ vignette NOTIFY vignetteChanged FINAL)
    Q_PROPERTY(int threshold READ threshold NOTIFY thresholdChanged FINAL)
    Q_PROPERTY(int gaussianBlur READ gaussianBlur NOTIFY gaussianBlurChanged FINAL)
    Q_PROPERTY(int straighten READ straighten NOTIFY straightenChanged FINAL)
    Q_PROPERTY(int horizontal READ horizontal NOTIFY horizontalChanged FINAL)
    Q_PROPERTY(int vertical READ vertical NOTIFY verticalChanged FINAL)
    Q_PROPERTY(QRectF area READ area WRITE setArea NOTIFY areaChanged RESET resetArea)

public:
    ImageDocument(QObject *parent = nullptr);
    ~ImageDocument() override;

    /**
     * The image was is displayed. This propriety is updated when the path change
     * or commands are applied.
     *
     * @see imageChanged
     */
    QImage image() const;
    qint64 retainedImageBytes() const;

    /**
     * This propriety store if the document was changed or not.
     *
     * @see setEdited
     * @see editedChanged
     */
    bool edited() const;

    /**
     * Change the edited value.
     * @param value The new value.
     */
    void setEdited(bool value);

    QUrl path() const;
    void setPath(const QUrl &path);

    /**
     * Rotate the image.
     * @param angle The angle of the rotation in degree.
     */
    Q_INVOKABLE void rotate(int angle);
    Q_INVOKABLE void transform(int mode, int angle);
    void annotate(const QPainterPath &path, const QColor &color);

    /**
     * Mirror the image.
     * @param horizontal Mirror the image horizontally.
     * @param vertical Mirror the image vertically.
     */
    Q_INVOKABLE void mirror(bool horizontal, bool vertical);

    /**
     * Resize the image.
     * @param width The width of the new image.
     * @param height The height of the new image.
     */
    Q_INVOKABLE void resize(int width, int height);
    Q_INVOKABLE void crop(int x, int y, int width, int height);

    /**
     * Undo the last edit on the images.
     */
    Q_INVOKABLE void undo();

    /**
     * Redo the last undone edit on the image.
     */
    Q_INVOKABLE void redo();

    /**
     * Cancel all the edit.
     */
    Q_INVOKABLE void cancel();

    /**
     * Save current edited image in place. This is a destructive operation and can't be reverted.
     * @return true iff the file saving operation was successful.
     */
    Q_INVOKABLE bool save();

    /**
     * Save current edited image as a new image.
     * @param location The location where to save the new image.
     * @return true iff the file saving operattion was successful.
     */
    Q_INVOKABLE bool saveAs(const QUrl &location);

    Q_INVOKABLE void adjustExposure(int value); // between -100 and 100
    Q_INVOKABLE void adjustBrilliance(int value); // between -100 and 100
    Q_INVOKABLE void adjustHighlights(int value); // between -100 and 100
    Q_INVOKABLE void adjustShadows(int value); // between -100 and 100
    Q_INVOKABLE void adjustBrightness(int value);// between -255 and 255
    Q_INVOKABLE void adjustContrast(int value); // between -255 and 255
    Q_INVOKABLE void adjustBlackPoint(int value); // between -100 and 100
    Q_INVOKABLE void adjustSaturation(int value); //between -255 and 255
    Q_INVOKABLE void adjustVibrance(int value); // between -100 and 100
    Q_INVOKABLE void adjustWarmth(int value); // between -100 and 100
    Q_INVOKABLE void adjustTint(int value); // between -100 and 100
    Q_INVOKABLE void adjustHue(int value); //between 0 and 180
    Q_INVOKABLE void adjustGamma(int value); //between -100 and 100
    Q_INVOKABLE void adjustSharpness(int value); //between 0 and 100
    Q_INVOKABLE void adjustDefinition(int value); // between 0 and 100
    Q_INVOKABLE void adjustNoiseReduction(int value); // between 0 and 100
    Q_INVOKABLE void adjustVignette(int value); // between -100 and 100
    Q_INVOKABLE void adjustThreshold(int value); //between 0 and 180
    Q_INVOKABLE void adjustGaussianBlur(int value);
    Q_INVOKABLE void toGray();
    Q_INVOKABLE void toBW();
    Q_INVOKABLE void addVignette();
    Q_INVOKABLE void applyColorPreset(const QString &preset);
    Q_INVOKABLE void addBorder(int thickness, const QColor &color);

    Q_INVOKABLE void applyChanges();

    int exposure() const;
    int brilliance() const;
    int highlights() const;
    int shadows() const;
    int brightness() const;
    int contrast() const;
    int blackPoint() const;
    int saturation() const;
    int vibrance() const;
    int warmth() const;
    int tint() const;
    int hue() const;
    int gamma() const;
    int sharpness() const;
    int definition() const;
    int noiseReduction() const;
    int vignette() const;
    int threshold() const;
    int gaussianBlur() const;
    int straighten() const;
    int horizontal() const;
    int vertical() const;

    QRectF area() const;
    void setArea(const QRectF &newArea);
    void resetArea();

    bool changesApplied() const;

    bool changesSaved() const;
    bool canUndo() const;
    bool canRedo() const;

Q_SIGNALS:
    void pathChanged(const QUrl &url);
    void imageChanged();
    void retainedImageBytesChanged();
    void editedChanged();
    void exposureChanged();
    void brillianceChanged();
    void highlightsChanged();
    void shadowsChanged();
    void brightnessChanged();
    void contrastChanged();
    void blackPointChanged();
    void saturationChanged();
    void vibranceChanged();
    void warmthChanged();
    void tintChanged();
    void areaChanged();
    void hueChanged();
    void sharpnessChanged();
    void definitionChanged();
    void noiseReductionChanged();
    void vignetteChanged();
    void gammaChanged();
    void thresholdChanged();
    void changesAppliedChanged();
    void gaussianBlurChanged();
    void straightenChanged();
    void horizontalChanged();
    void verticalChanged();
    void changesSavedChanged();
    void canUndoChanged();
    void canRedoChanged();

private:
    bool queueEdit(const QString &key, std::function<void()> operation);
    void startNextEdit();
    void finishPendingEdits();
    void notifyPendingEdits();
    bool hasPendingEdits() const;
    void finishImageLoad(QFutureWatcher<QImage> *watcher);
    void finishCommand(QFutureWatcher<QImage> *watcher);
    void runCommand(Command *command, QImage source,
                    std::function<bool(Command *, const QImage &)> publish,
                    bool premultiplied = false, bool identity = false);
    QList<QPair<QString, std::function<void()>>> m_pendingEdits;
    QFutureWatcher<QImage> *m_imageLoadWatcher = nullptr;
    QFutureWatcher<QImage> *m_commandWatcher = nullptr;
    std::function<void(const QImage &)> m_publishCommand;
    bool m_dispatchingEdit = false;
    bool m_publishingCommand = false;
    void startPendingImageLoad();
    bool m_imageLoadRunning = false;
    bool m_imageLoadPending = false;
    std::shared_ptr<std::atomic_bool> m_imageLoadCancel;
    QUrl m_path;
    QStack<Command *> m_undos;
    QStack<Command *> m_redos;
    QStack<QImage> m_redoImages;
    QImage m_image;
    QImage m_originalImage;
    QImage m_transformBaseImage;
    bool m_edited = false;
    int m_exposure = 0;
    int m_brilliance = 0;
    int m_highlights = 0;
    int m_shadows = 0;
    int m_brightness = 0;
    int m_contrast = 0;
    int m_blackPoint = 0;
    int m_saturation = 0;
    int m_vibrance = 0;
    int m_warmth = 0;
    int m_tint = 0;
    int m_hue = 0;
    int m_gamma = 0;
    int m_sharpness = 0;
    int m_definition = 0;
    int m_noiseReduction = 0;
    int m_vignette = 0;
    int m_threshold = 0;
    int m_gaussianBlur = 0;
    int m_straighten = 0;
    int m_horizontal = 0;
    int m_vertical = 0;
    QRectF m_area;

    void resetValues();
    void clearUndoStack();
    void clearRedoStack();
    void pushCommand(Command *command);
    void applyTrackedAdjustment(int &member, int value, const QString &key, const std::function<QImage(QImage &)> &transformation, const std::function<void()> &emitChanged);
    void tagAdjustmentState(Command *command, const QString &key, int oldValue, int newValue);
    void restoreCommandState(Command *command, bool redoState);
    void restoreAdjustmentValue(const QString &key, int value);
    void restoreTransformValue(int mode, int value);
    bool m_changesApplied = true;
    bool m_changesSaved = true;
};
