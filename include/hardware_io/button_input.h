#ifndef BUTTON_INPUT_H
#define BUTTON_INPUT_H

#include <QObject>
#include <QPointer>
#include <QSet>
#include <QLibrary>
#include <QTimer>

struct ButtonInput
{
    enum Kind { None, Keyboard, Mouse, Joystick, Hat } kind = None;
    int device = 0; // SDL instance ID, never a device-list index.
    int button = 0;
    int direction = 0;
    QString label;
    bool operator==(const ButtonInput &other) const {
        return kind == other.kind && device == other.device && button == other.button && direction == other.direction;
    }
    bool valid() const { return kind != None; }
};
Q_DECLARE_METATYPE(ButtonInput)

// Shares physical input events, never action bindings. Consumers own their bindings.
class ButtonInputs : public QObject
{
    Q_OBJECT
public:
    static ButtonInputs *instance();
    bool beginCapture(QObject *owner);
    void endCapture(QObject *owner);
    bool capturing() const { return !captureOwner_.isNull(); }
    bool globalKeyboardAvailable() const;
signals:
    void pressed(const ButtonInput &input);
    void deviceRemoved(int instanceId);
protected:
    bool eventFilter(QObject *object, QEvent *event) override;
private:
    explicit ButtonInputs(QObject *parent);
    ~ButtonInputs() override;
    void poll();
    QPointer<QObject> captureOwner_;
    QTimer timer_;
    QSet<int> keysDown_;
    QSet<int> devices_;
    unsigned mouseDown_ = 0;
    bool videoReady_ = false;
    QLibrary x11_;
    void *display_ = nullptr;
    using QueryKeymap = int (*)(void *, char *);
    using KeycodeToKeysym = unsigned long (*)(void *, unsigned char, int);
    QueryKeymap queryKeymap_ = nullptr;
    KeycodeToKeysym keycodeToKeysym_ = nullptr;
};

#endif
