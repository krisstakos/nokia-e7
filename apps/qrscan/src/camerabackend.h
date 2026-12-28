#ifndef QRSCAN_CAMERABACKEND_H
#define QRSCAN_CAMERABACKEND_H

#include <QObject>
#include <QImage>

class QrDecoder;

// Rear camera: preview frames for the screen, and (when the phone can) a
// sharper, larger stream just for decoding.
// Phone: native ECam (camera_symbian.cpp).
// Simulator/desktop: a test picture, moved around a little (camera_stub.cpp).
class CameraBackend : public QObject
{
    Q_OBJECT
public:
    static CameraBackend *create(QObject *parent);

    virtual void start() = 0;           // async: frames follow, or failed()
    virtual void stop() = 0;            // releases the camera for other apps
    virtual int zoomLevels() const { return 1; }   // 1 = no zoom
    virtual void setZoomLevel(int) {}
    virtual bool hasLight() const { return false; }
    virtual void setLight(bool) {}
    virtual void snap() = 0;            // a still photo -> still() or failed()
    // True while decodeFrame() is being sent: then the preview is display only.
    virtual bool decodeStream() const { return false; }
    virtual QString info() const { return QString(); }

    // Grey frames are copied only while the decoder can take one.
    void setDecoder(QrDecoder *d) { m_decoder = d; }

signals:
    void frame(const QImage &image);        // preview, RGB32 or RGB16
    void decodeFrame(const QImage &grey);   // Indexed8 grey, for the decoder only
    void still(const QImage &grey);         // the snapped photo, grey
    void infoChanged();
    void lightChanged();
    void failed(const QString &message);

protected:
    explicit CameraBackend(QObject *parent) : QObject(parent), m_decoder(0) {}
    QrDecoder *m_decoder;
};

#endif
