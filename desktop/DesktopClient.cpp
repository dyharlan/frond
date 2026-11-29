#include "DesktopClient.h"
#include <QDir>

DesktopClient::DesktopClient(QObject* parent) : QObject(parent) {
    deadline.setSingleShot(true);
    connect(&deadline, &QTimer::timeout, this, &DesktopClient::stalled);
    lostConnection.setSingleShot(true); lostConnection.setInterval(1000);
    connect(&lostConnection, &QTimer::timeout, this, [this] {
        if (!expectingExit && running()) emit error(tr("The emulator control connection closed."));
    });
    connect(&server, &QLocalServer::newConnection, this, [this] {
        auto* connection = server.nextPendingConnection();
        if (socket) { connection->deleteLater(); return; }
        socket = connection;
        server.close();
        connect(socket, &QLocalSocket::readyRead, this, [this, connection] {
            // Replies are handled from the event loop, never inside the socket's own signal, so a
            // slot may run a nested loop that frees the socket.
            if (socket == connection) QMetaObject::invokeMethod(this, [this, connection] { if (socket == connection) receive(); }, Qt::QueuedConnection);
        });
        connect(socket, &QLocalSocket::disconnected, this, [this, connection] {
            if (socket != connection) return;
            // A crashing core closes the socket just before it exits; give the exit a moment so
            // only the crash is reported.
            if (ready && !expectingExit && running()) lostConnection.start();
            ready = false;
        });
        QMetaObject::invokeMethod(this, [this, connection] { if (socket == connection) receive(); }, Qt::QueuedConnection);
    });
    connect(&process, &QProcess::readyReadStandardOutput, this, [this] {
        emit diagnostic(QString::fromLocal8Bit(process.readAllStandardOutput()));
    });
    connect(&process, &QProcess::readyReadStandardError, this, [this] {
        emit diagnostic(QString::fromLocal8Bit(process.readAllStandardError()));
    });
    connect(&process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) { fail(process.errorString()); emit finished(); }
    });
    connect(&process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this](int code, QProcess::ExitStatus status) {
        if (!expectingExit && (status == QProcess::CrashExit || code != 0))
            emit error(tr("The emulator stopped unexpectedly."));
        else if (!expectingExit) emit error(tr("The emulator stopped."));
        deadline.stop(); lostConnection.stop(); ready = false; pending.clear(); backgroundId = 0;
        if (socket) { socket->disconnect(this); socket->deleteLater(); socket = nullptr; }
        server.close(); directory.reset();
        emit finished();
    });
}
DesktopClient::~DesktopClient() {
    // Only our child process is stopped; an interrupted save keeps the previous file.
    server.disconnect(this); deadline.disconnect(this); lostConnection.disconnect(this);
    if (socket) socket->disconnect(this);
    process.disconnect(this);
    if (running()) { process.kill(); process.waitForFinished(3000); }
}
bool DesktopClient::start(const QString& core, const QStringList& arguments, const QProcessEnvironment& environment) {
    if (running()) return false;
    if (socket) { socket->disconnect(this); socket->deleteLater(); socket = nullptr; }
    lostConnection.stop();
    server.close(); input.clear(); pending.clear(); backgroundId = 0; ready = false; expectingExit = false;
    directory = std::make_unique<QTemporaryDir>(QDir::tempPath() + "/frond-XXXXXX");
    if (!directory->isValid()) { emit error(tr("Could not create the private control directory.")); return false; }
    server.setSocketOptions(QLocalServer::UserAccessOption);
    if (!server.listen(directory->path() + "/control")) { emit error(server.errorString()); return false; }
    process.setProcessEnvironment(environment);
    process.setProgram(core);
    process.setArguments(arguments + QStringList{"--desktop-socket", server.fullServerName()});
    deadline.start(30000);
    process.start();
    return true;
}
bool DesktopClient::request(const QString& command, const QString& argument) {
    if (!available() || !socket) return false;
    pending = command;
    if (command == "quit") expectingExit = true;
    const auto line = QByteArray::number(++serial) + '\t' + command.toUtf8() + '\t' + argument.toUtf8().toHex() + '\n';
    if (line.size() > 32768 || socket->write(line) != line.size()) {
        pending.clear(); emit error(tr("Could not send the emulator command.")); return false;
    }
    deadline.start(120000);
    return true;
}
bool DesktopClient::requestBackground(const QString& command, const QString& argument) {
    if (!available() || !socket || backgroundId) return false;
    backgroundId = ++serial;
    backgroundCommand = command;
    const auto line = QByteArray::number(backgroundId) + '\t' + command.toUtf8() + '\t' + argument.toUtf8().toHex() + '\n';
    if (line.size() > 32768 || socket->write(line) != line.size()) { backgroundId = 0; return false; }
    return true;
}
bool DesktopClient::cancelFiles() {
    if (!socket || !QStringList({"sd-create", "sd-insert", "sd-export", "sd2-create", "sd2-insert", "sd2-export", "ms-create", "ms-insert", "ms-export", "psion-sync", "psion-backup", "psion-restore", "psion-put", "psion-get"}).contains(pending)) return false;
    const auto line = QByteArray("0\tcancel-files\t") + QByteArray::number(serial).toHex() + '\n';
    return socket->write(line) == line.size();
}
void DesktopClient::receive() {
    if (!socket) return;
    input += socket->readAll();
    if (input.size() > 1024 * 1024) return fail(tr("The emulator sent an oversized control response."));
    while (input.contains('\n')) {
        const auto at = input.indexOf('\n');
        const auto fields = input.first(at).split('\t');
        input.remove(0, at + 1);
        if (fields.size() != 4) return fail(tr("The emulator sent an invalid control response."));
        if (fields[0] == "0" && fields[1] == "event") {
            // An event name from a newer core is skipped; a known one that is malformed or out of order fails.
            static const QList<QByteArray> knownEvents{"ready", "close", "shortcut", "pointer-press", "microphone", "camera", "serial", "usb",
                                                       "infrared", "bluetooth", "dana-view", "card", "rumble", "sd-progress", "attention", "sync",
                                                       "winmo-apps", "winmo-apps-error"};
            if (!knownEvents.contains(fields[2])) continue;
            if (fields[2] == "ready" && !ready) { ready = true; deadline.stop(); emit started(); }
            else if (fields[2] == "close" && ready) emit closeRequested();
            else if (fields[2] == "pointer-press" && ready) {
                const auto time = QByteArray::fromHex(fields[3]);
                bool ok = false;
                const auto value = time.toUInt(&ok);
                if (ok && time == QByteArray::number(value) && time.toHex() == fields[3])
                    emit pointerPressed(value);
                else return fail(tr("The emulator sent an invalid control event."));
            }
            else if (fields[2] == "shortcut" && ready && fields[3].size() % 2 == 0 &&
                     QByteArray::fromHex(fields[3]).toHex() == fields[3])
                emit shortcut(QString::fromUtf8(QByteArray::fromHex(fields[3])));
            else if (fields[2] == "microphone" && ready && fields[3].size() % 2 == 0 &&
                     QByteArray::fromHex(fields[3]).toHex() == fields[3])
                emit microphoneState(QString::fromUtf8(QByteArray::fromHex(fields[3])));
            else if (fields[2] == "camera" && ready && fields[3].size() % 2 == 0 &&
                     QByteArray::fromHex(fields[3]).toHex() == fields[3])
                emit cameraState(QString::fromUtf8(QByteArray::fromHex(fields[3])));
            else if (fields[2] == "serial" && ready && fields[3].size() % 2 == 0 &&
                     QByteArray::fromHex(fields[3]).toHex() == fields[3])
                emit serialState(QString::fromUtf8(QByteArray::fromHex(fields[3])));
            else if (fields[2] == "usb" && ready && fields[3].size() % 2 == 0 &&
                     QByteArray::fromHex(fields[3]).toHex() == fields[3])
                emit usbState(QString::fromUtf8(QByteArray::fromHex(fields[3])));
            else if (fields[2] == "sync" && ready && fields[3].size() % 2 == 0 &&
                     QByteArray::fromHex(fields[3]).toHex() == fields[3])
                emit syncState(QString::fromUtf8(QByteArray::fromHex(fields[3])));
            else if ((fields[2] == "winmo-apps" || fields[2] == "winmo-apps-error") && ready &&
                     fields[3].size() % 2 == 0 && QByteArray::fromHex(fields[3]).toHex() == fields[3])
                emit installedPrograms(fields[2] == "winmo-apps", QString::fromUtf8(QByteArray::fromHex(fields[3])));
            else if (fields[2] == "infrared" && ready && fields[3].size() % 2 == 0 &&
                     QByteArray::fromHex(fields[3]).toHex() == fields[3])
                emit infraredState(QString::fromUtf8(QByteArray::fromHex(fields[3])));
            else if (fields[2] == "bluetooth" && ready && fields[3].size() % 2 == 0 &&
                     QByteArray::fromHex(fields[3]).toHex() == fields[3])
                emit bluetoothState(QString::fromUtf8(QByteArray::fromHex(fields[3])));
            else if (fields[2] == "dana-view" && ready && fields[3].size() % 2 == 0 &&
                     QByteArray::fromHex(fields[3]).toHex() == fields[3])
                emit danaViewState(QString::fromUtf8(QByteArray::fromHex(fields[3])));
            else if (fields[2] == "card" && ready && fields[3].size() % 2 == 0 &&
                     QByteArray::fromHex(fields[3]).toHex() == fields[3])
                emit cardState(QString::fromUtf8(QByteArray::fromHex(fields[3])));
            else if (fields[2] == "rumble" && ready && fields[3].size() % 2 == 0 &&
                     QByteArray::fromHex(fields[3]).toHex() == fields[3])
                emit rumbleState(QString::fromUtf8(QByteArray::fromHex(fields[3])) == "on");
            else if (fields[2] == "attention" && ready && fields[3].size() % 2 == 0 &&
                     QByteArray::fromHex(fields[3]).toHex() == fields[3])
                emit attentionState(QString::fromUtf8(QByteArray::fromHex(fields[3])));
            else if (fields[2] == "sd-progress" && ready && fields[3].size() % 2 == 0 &&
                     QByteArray::fromHex(fields[3]).toHex() == fields[3]) {
                const auto parts = QString::fromUtf8(QByteArray::fromHex(fields[3])).split(' ');
                bool doneOk = false, totalOk = false;
                const auto done = parts.value(0).toLongLong(&doneOk), total = parts.value(1).toLongLong(&totalOk);
                if (parts.size() != 2 || !doneOk || !totalOk || done < 0 || total < done)
                    return fail(tr("The emulator sent an unexpected event."));
                // A long card job is still working; give it a fresh deadline.
                if (!pending.isEmpty()) deadline.start();
                emit sdProgress(done, total);
            }
            else return fail(tr("The emulator sent an unexpected event."));
            continue;
        }
        if (backgroundId && fields[0] == QByteArray::number(backgroundId) && (fields[1] == "ok" || fields[1] == "error") &&
            fields[3].size() % 2 == 0 && QByteArray::fromHex(fields[3]).toHex() == fields[3]) {
            const auto command = backgroundCommand;
            backgroundId = 0;
            emit backgroundResult(command, fields[1] == "ok", QString::fromUtf8(QByteArray::fromHex(fields[3])));
            continue;
        }
        if (pending.isEmpty() || fields[0] != QByteArray::number(serial) ||
            (fields[1] != "ok" && fields[1] != "error") || fields[3].size() % 2)
            return fail(tr("The emulator sent an unexpected command response."));
        const auto decoded = QByteArray::fromHex(fields[3]);
        if (decoded.toHex() != fields[3]) return fail(tr("The emulator sent invalid response text."));
        const auto command = pending;
        pending.clear(); deadline.stop();
        if (command == "quit") { ready = false; deadline.start(10000); }
        emit result(command, fields[1] == "ok", QString::fromUtf8(fields[2]), QString::fromUtf8(decoded));
    }
}
void DesktopClient::fail(const QString& message) {
    ready = false; deadline.stop();
    emit error(message);
    emit stalled();
}
void DesktopClient::forceStop() { expectingExit = true; if (running()) process.kill(); }
