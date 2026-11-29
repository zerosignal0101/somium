#pragma once

#include <QObject>
#include <QString>

#include <memory>

class QTimer;

namespace somium {

struct MidiPort
{
    QString name;
    int id;
};

class MidiInput final : public QObject
{
    Q_OBJECT

public:
    explicit MidiInput(QObject *parent);
    ~MidiInput() override;

    QList<MidiPort> ports(QString &error) const;
    bool open(int id, QString &error);
    void close();

signals:
    void noteOn(int note);
    void disconnected(const QString &reason);

private:
    void poll();
    struct State;
    std::unique_ptr<State> state_;
    QTimer *timer_;
};

} // namespace somium
