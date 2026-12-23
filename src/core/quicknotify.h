#pragma once
#include <QObject>
#include <QString>
#include <QElapsedTimer>
#include <QStringList>
namespace kconvert {
class ConversionQueue;
// Desktop notifications for one-click actions. The optional service is never
// required for running conversions, and a failure is still visible if absent.
class QuickNotifications final : public QObject {
    Q_OBJECT
public:
    explicit QuickNotifications(QObject *parent=nullptr);
    void attach(ConversionQueue *queue,int total,qint64 targetBytes=0,int aggregateInputs=0,bool aggregateDocuments=false);
    bool showError(const QString &error);
    void addWarning(const QString &warning);
private Q_SLOTS:
    void actionInvoked(uint id,const QString &action);
    void notificationClosed(uint id,uint reason);
private:
    bool message(const QString &summary,const QString &body,bool busy,bool error,int progress=-1);
    void update(bool force=false);
    void onFinished(int succeeded,int failed,int cancelled);
    ConversionQueue *queue_=nullptr;
    uint id_=0;
    bool enabled_=false, progressDismissed_=false, final_=false,aggregateDocuments_=false;
    int total_=0,completed_=0,activeProgress_=-1,aggregateInputs_=0;
    qint64 targetBytes_=0;
    QString current_;
    QStringList errors_,warnings_,folderResults_;
    QElapsedTimer elapsed_;
};
}
