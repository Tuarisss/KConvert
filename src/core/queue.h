#pragma once
#include "core/backend.h"
#include <QObject>
#include <QProcess>
#include <QTemporaryDir>
#include <memory>
namespace kconvert {
class ConversionQueue final : public QObject {
    Q_OBJECT
public:
    explicit ConversionQueue(QObject *parent=nullptr);
    ~ConversionQueue() override;
    void start(const QStringList &sources,const Format &format,const Options &options,const QString &destinationDirectory);
    void cancel();
    bool isRunning() const { return running_; }
Q_SIGNALS:
    void itemStarted(int index,int total,QString source);
    void itemFinished(int index,int total,QString source,QString output,QString error);
    void progress(int completed,int total);
    void activeProgress(int value);
    void logMessage(QString text);
    void finished(int succeeded,int failed,int cancelled);
private:
    int logicalCount() const;
    void next();
    void launch();
    void finishOrRetry();
    void completeCommand(int exitCode,QProcess::ExitStatus exitStatus);
    void onProcessError(QProcess::ProcessError error);
    void finishItem(QString output,QString error,bool cancelled=false);
    void finishAll();
    void readStdout();
    void readStderr();
    QString validatedOutput(QString &error) const;
    QString validatedFolder(QString &error) const;
    QString publishOutput(QString &error);
    void terminateProcess(int signal);
    void requestTermination();
    QStringList sources_;
    Format format_;
    Options options_;
    QString dest_, currentDest_;
    bool running_=false,cancelRequested_=false,active_=false, directoryProtocolError_=false;
    int index_=0, commandIndex_=0,retryCount_=0,succeeded_=0,failed_=0,cancelled_=0;
    std::unique_ptr<QTemporaryDir> work_;
    Plan plan_;
    QProcess process_;
    qint64 processGroup_=0;
    QByteArray stdoutTail_, stderrTail_;
};
}
