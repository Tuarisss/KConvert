#include "core/quicknotify.h"
#include "core/queue.h"
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QFileInfo>
#include <QDir>
#include <QVariantMap>
#include <QApplication>
#include <QMessageBox>
#include <QTextStream>
#include <algorithm>
namespace kconvert {
namespace {
constexpr auto service="org.freedesktop.Notifications";
constexpr auto path="/org/freedesktop/Notifications";
constexpr auto interface="org.freedesktop.Notifications";
void fallbackError(const QString &text){
    QTextStream(stderr)<<text<<Qt::endl;
    if(QApplication::platformName()!=QStringLiteral("offscreen")&&QApplication::platformName()!=QStringLiteral("minimal"))
        QMessageBox::critical(nullptr,QStringLiteral("KConvert"),text);
}
}
QuickNotifications::QuickNotifications(QObject *parent):QObject(parent){
    auto bus=QDBusConnection::sessionBus();
    if(!bus.isConnected()||!bus.interface())return;
    const auto registered=bus.interface()->isServiceRegistered(QString::fromLatin1(service));
    if(!registered.isValid()||!registered.value())return;
    enabled_=true;
    bus.connect(QString::fromLatin1(service),QString::fromLatin1(path),QString::fromLatin1(interface),
                QStringLiteral("ActionInvoked"),this,SLOT(actionInvoked(uint,QString)));
    bus.connect(QString::fromLatin1(service),QString::fromLatin1(path),QString::fromLatin1(interface),
                QStringLiteral("NotificationClosed"),this,SLOT(notificationClosed(uint,uint)));
}
bool QuickNotifications::message(const QString &summary,const QString &body,bool busy,bool error,int progress){
    if(!enabled_)return false;
    auto msg=QDBusMessage::createMethodCall(QString::fromLatin1(service),QString::fromLatin1(path),
                                           QString::fromLatin1(interface),QStringLiteral("Notify"));
    QVariantMap hints;
    hints.insert(QStringLiteral("desktop-entry"),QStringLiteral("org.kconvert.KConvert"));
    hints.insert(QStringLiteral("urgency"),QVariant::fromValue(static_cast<uchar>(error?2:1)));
    hints.insert(QStringLiteral("transient"),busy);
    if(busy&&progress>=0)hints.insert(QStringLiteral("value"),progress);
    const QStringList actions=busy?QStringList{QStringLiteral("cancel"),QStringLiteral("Cancel")}:QStringList{};
    msg<<QStringLiteral("KConvert")<<id_<<QStringLiteral("org.kconvert.KConvert")
       <<summary<<body.toHtmlEscaped().replace(QLatin1Char('\n'),QStringLiteral("<br/>"))
       <<actions<<hints<<(busy?0:(error?10000:5000));
    const auto reply=QDBusConnection::sessionBus().call(msg,QDBus::Block,1000);
    QDBusReply<uint> result(reply);
    if(!result.isValid()){enabled_=false;return false;}
    id_=result.value();
    return true;
}
bool QuickNotifications::showError(const QString &error){
    if(message(QStringLiteral("Conversion failed"),error.left(1500),false,true))return true;
    fallbackError(error);
    return false;
}
void QuickNotifications::addWarning(const QString &warning){
    if(warning.startsWith(QStringLiteral("Attempt "))||warning.startsWith(QStringLiteral("Output: "))||warning.startsWith(QStringLiteral("Published ")))return;
    if(warnings_.size()<2&&!warnings_.contains(warning))warnings_<<warning.left(240);
}
void QuickNotifications::attach(ConversionQueue *queue,int total,qint64 targetBytes,int aggregateInputs,bool aggregateDocuments){
    queue_=queue;total_=total;targetBytes_=targetBytes;aggregateInputs_=aggregateInputs;aggregateDocuments_=aggregateDocuments;elapsed_.start();
    connect(queue,&ConversionQueue::itemStarted,this,[this](int,int,const QString &source){
        current_=QFileInfo(source).fileName();activeProgress_=-1;update();
    });
    connect(queue,&ConversionQueue::activeProgress,this,[this](int progress){
        activeProgress_=progress;update();
    });
    connect(queue,&ConversionQueue::progress,this,[this](int complete,int totalCount){
        completed_=complete;total_=totalCount;update();
    });
    connect(queue,&ConversionQueue::itemFinished,this,[this](int,int,const QString &source,const QString &output,const QString &error){
        if(!error.isEmpty()&&!error.startsWith(QStringLiteral("Cancelled"))&&errors_.size()<3)
            errors_.append(QFileInfo(source).fileName()+QStringLiteral(": ")+error.left(400));
        else if(error.isEmpty()&&aggregateInputs_>0&&!output.isEmpty())
            folderResults_.append(QFileInfo(output).fileName());
        else if(error.isEmpty()&&QFileInfo(output).isDir()&&folderResults_.size()<3){
            const QDir folder(output);
            const auto count=folder.entryList(QDir::Files|QDir::NoDotAndDotDot).size();
            const bool pdfPages=folder.entryList({QStringLiteral("*.pdf")},QDir::Files|QDir::NoDotAndDotDot).size()==count;
            folderResults_.append((pdfPages?QStringLiteral("%1: %2 PDF page file(s)"):QStringLiteral("%1: %2 page image(s)"))
                                  .arg(QFileInfo(output).fileName()).arg(count));
        }
    });
    connect(queue,&ConversionQueue::logMessage,this,&QuickNotifications::addWarning);
    connect(queue,&ConversionQueue::finished,this,&QuickNotifications::onFinished);
    update(true);
}
void QuickNotifications::update(bool force){
    if(final_||progressDismissed_||!enabled_||(!force&&elapsed_.elapsed()<750))return;
    auto body=aggregateInputs_>0?(aggregateDocuments_?QStringLiteral("%1 selected PDFs → one PDF"):QStringLiteral("%1 selected images → one PDF")).arg(aggregateInputs_):
        QStringLiteral("%1 of %2 files completed").arg(completed_).arg(total_)
            +(current_.isEmpty()?QString{}:QStringLiteral("\n")+current_);
    if(targetBytes_>0)body+=QStringLiteral("\nLimit: %1 bytes per file").arg(targetBytes_);
    const int value=total_>0?std::clamp((completed_*100+std::max(0,activeProgress_))/total_,0,99):-1;
    message(aggregateInputs_>0?(aggregateDocuments_?QStringLiteral("Merging PDFs…"):QStringLiteral("Merging images…")):
            (targetBytes_>0?QStringLiteral("Compressing files…"):QStringLiteral("Converting files…")),body,true,false,value);
    elapsed_.restart();
}
void QuickNotifications::onFinished(int succeeded,int failed,int cancelled){
    final_=true;
    QString body=aggregateInputs_>0?
        (succeeded>0?(aggregateDocuments_?QStringLiteral("Created one PDF from %1 PDFs.\nOriginal files are unchanged."):QStringLiteral("Created one PDF from %1 images.\nOriginal files are unchanged.")).arg(aggregateInputs_):
                     QStringLiteral("No merged PDF was published.\nOriginal files are unchanged.")):
        QStringLiteral("%1 converted · %2 failed · %3 cancelled.\nOriginal files are unchanged.")
            .arg(succeeded).arg(failed).arg(cancelled);
    if(targetBytes_>0&&succeeded>0)body+=QStringLiteral("\nEvery successful output is at most %1 bytes.").arg(targetBytes_);
    if(!folderResults_.isEmpty())body+=QLatin1Char('\n')+folderResults_.join(QLatin1Char('\n'));
    if(!errors_.isEmpty())body+=QLatin1Char('\n')+errors_.join(QLatin1Char('\n'));
    if(!warnings_.isEmpty()&&failed==0&&succeeded>0)body+=QStringLiteral("\nNote: ")+warnings_.join(QLatin1Char('\n'));
    const auto title=failed?QStringLiteral("Conversion finished with errors"):
                   (cancelled?QStringLiteral("Conversion cancelled"):QStringLiteral("Conversion complete"));
    if(progressDismissed_)id_=0;
    if(!message(title,body,false,failed>0)&&failed>0)fallbackError(body);
}
void QuickNotifications::actionInvoked(uint id,const QString &action){
    if(!final_&&id==id_&&action==QStringLiteral("cancel")&&queue_)queue_->cancel();
}
void QuickNotifications::notificationClosed(uint id,uint){
    if(!final_&&id==id_){progressDismissed_=true;id_=0;}
}
}
