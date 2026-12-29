// SPDX-License-Identifier: GPL-3.0-or-later
#include "ClipboardShare.h"
#include "ClipboardWireV2.h"
#include "../desktop/portal/ClipboardPaths.h"
#include <QBuffer>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImageReader>
#include <QMimeData>
#include <QSaveFile>
#include <QThread>
#include <QPointer>
#include <array>
#include <memory>
#include <fcntl.h>
#include <sys/xattr.h>
#include <unistd.h>

namespace {
using Parts=std::array<QByteArray,TXCount>;
constexpr auto in="/to-host",out="/to-guest";
bool safeSize(QSize s){return !s.isEmpty() && s.width()<=32768 && s.height()<=32768 && qint64(s.width())*s.height()<=33554432;}
QImage decode(const QByteArray& png){
    QBuffer b;b.setData(png);b.open(QIODevice::ReadOnly);
    QImageReader reader(&b,"png");
    return safeSize(reader.size()) ? reader.read() : QImage();
}
bool readableHost(const QMimeData* mime) {
    if(!mime || mime->hasFormat("org.nspasteboard.ConcealedType") ||
       mime->hasFormat("application/x-keepassxc"))return false;
    return mime->data("application/x-kde-passwordManagerHint")!="secret";
}
QByteArray urlBytes(const QMimeData* mime){
    QByteArray bytes;
    if(mime->hasUrls()){
        for(const QUrl& u:mime->urls()){
            if(!u.isLocalFile())return {};
            bytes+=u.toEncoded()+"\r\n";
            if(bytes.size()>txLimit(TXURLs))return {};
        }
    }else{
        bytes=mime->data("x-special/gnome-copied-files");
        if(bytes.startsWith("copy\n"))bytes.remove(0,5);
        else if(bytes.startsWith("cut\n"))bytes.remove(0,4);
        else return {};
    }
    return hostToMacUrls(bytes);
}
bool collect(const QMimeData* m,Parts& parts){
    if(!readableHost(m))return false;
    // File URLs take precedence over previews. Web links remain ordinary text.
    if(m->hasFormat("x-special/gnome-copied-files") || (m->hasUrls() && !m->urls().isEmpty() && m->urls().first().isLocalFile())){
        parts[TXURLs]=urlBytes(m);
        return !parts[TXURLs].isEmpty();
    }
    if(m->hasText())parts[TXText]=m->text().toUtf8();
    if(m->hasHtml())parts[TXHTML]=m->html().toUtf8();
    parts[TXRTF]=m->data("text/rtf");
    if(parts[TXRTF].isEmpty())parts[TXRTF]=m->data("application/rtf");
    if(m->hasFormat("image/png"))parts[TXPNG]=m->data("image/png");
    if(parts[TXPNG].isEmpty() && m->hasImage()){
        QImage img=qvariant_cast<QImage>(m->imageData());
        QBuffer b(&parts[TXPNG]);
        if(safeSize(img.size()) && b.open(QIODevice::WriteOnly) && !img.save(&b,"PNG"))parts[TXPNG].clear();
    }
    return true;
}
std::unique_ptr<QMimeData> unpack(const Parts& parts){
    auto data=std::make_unique<QMimeData>();
    if(!parts[TXURLs].isEmpty()){
        QByteArray urls=macToHostUrls(parts[TXURLs]);
        if(urls.isEmpty())return {};
        QList<QUrl> files;
        for(auto line:urls.split('\n'))if(!line.trimmed().isEmpty())files<<QUrl::fromEncoded(line.trimmed(),QUrl::StrictMode);
        if(files.isEmpty())return {};
        data->setUrls(files);
        data->setData("x-special/gnome-copied-files","copy\n"+urls.replace("\r\n","\n").trimmed());
        data->setData("application/x-kde-cutselection","0");
        return data;
    }
    if(!parts[TXText].isEmpty())data->setText(QString::fromUtf8(parts[TXText]));
    if(!parts[TXHTML].isEmpty())data->setHtml(QString::fromUtf8(parts[TXHTML]));
    if(!parts[TXRTF].isEmpty()){
        data->setData("text/rtf",parts[TXRTF]);data->setData("application/rtf",parts[TXRTF]);
    }
    if(!parts[TXPNG].isEmpty()){
        QImage img=decode(parts[TXPNG]);
        if(img.isNull())return {};
        data->setImageData(img);data->setData("image/png",parts[TXPNG]);
    }
    return data;
}
// Claim by rename before opening, so a new copy cannot be deleted by an
// earlier read. Only consume a private regular file owned by this account.
bool take(const QString &folder,TXHeader &h,Parts &p) {
    auto dir=QFile::encodeName(folder);
    int d=open(dir.constData(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(d<0)return false;
    int fd=-1;
    if(!renameat(d,"to-host",d,".read-host")){
        fd=openat(d,".read-host",O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
        unlinkat(d,".read-host",0);
    }
    close(d);
    if(fd<0)return false;
    struct stat st{};
    bool valid=!fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_uid==getuid() && st.st_nlink==0;
    QFile f;
    if(!f.open(fd,QIODevice::ReadOnly,QFileDevice::AutoCloseHandle)){close(fd);return false;}
    if(!valid || f.read((char*)&h,sizeof h)!=sizeof h || !txValid(&h,st.st_size))return false;
    for(int i=0;i<TXCount;i++){
        if(!h.sizes[i])continue;
        p[i]=f.read(h.sizes[i]);
        if(p[i].size()!=h.sizes[i])return false;
    }
    return true;
}
}

ClipboardShare::ClipboardShare(QObject* parent):QObject(parent){
    connect(QGuiApplication::clipboard(),&QClipboard::dataChanged,this,&ClipboardShare::fromHost);
    connect(&watcher_,&QFileSystemWatcher::directoryChanged,this,&ClipboardShare::fromGuest);
    retry_.setInterval(450);
    connect(&retry_,&QTimer::timeout,this,&ClipboardShare::fromGuest);
}
QString ClipboardShare::folderIn(const QString& root){
    return root+QStringLiteral("/Users/darwin/Library/Caches/Apfelkern");
}
void ClipboardShare::start(const QString& folder){
    stop();
    if(!QDir().mkpath(folder))return;
    rich_=qEnvironmentVariable("TUX_BRIDGE_DIR")==folder+"/TuxBridge" &&
          QFileInfo(folder+"/TuxBridge/active").isFile();
    folder_=rich_ ? folder+"/TuxBridge" : folder;
    QFile::remove(folder_+out);QFile::remove(folder_+in);
    last_.clear();lastWrite_=0;
    watcher_.addPath(folder_);
    if(rich_){
        QFile on(folder_+"/share");
        if(!on.open(QIODevice::WriteOnly|QIODevice::NewOnly) && !QFileInfo::exists(on.fileName())){stop();return;}
        retry_.start();
    }
    fromHost();
}
void ClipboardShare::stop(){
    if(!active())return;
    retry_.stop();watcher_.removePath(folder_);
    if(rich_)QFile::remove(folder_+"/share");
    QFile::remove(folder_+out);QFile::remove(folder_+in);
    folder_.clear();last_.clear();rich_=false;
}
void ClipboardShare::fromHost(){
    QClipboard *cb=QGuiApplication::clipboard();
    if(!active() || applying_ || cb->ownsClipboard())return;
    const QMimeData *m=cb->mimeData();
    if(!m)return;
    const auto when=txNow();
    Parts data;
    if(rich_){if(!collect(m,data))return;}
    else {
        if(!readableHost(m))return;
        const QString text=m->text();
        if(text.isEmpty()||text==last_)return;
        data[0]=text.toUtf8();if(data[0].size()>(1<<20))return;
    }
    TXHeader h{};h.magic=TXMagic;h.micros=when;
    qsizetype size=0;
    for(int i=0;i<TXCount;i++){
        if(data[i].size()>txLimit(i))return;
        h.sizes[i]=data[i].size();size+=data[i].size();
    }
    if(!active() || !txValid(&h,sizeof h+size) || when<lastWrite_)return;
    QSaveFile f(folder_+out);
    if(!f.open(QIODevice::WriteOnly))return;
    if(!f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner))return;
    const uint32_t owner[2]={501,20};
    if(rich_ && fsetxattr(f.handle(),"user.idroid.owner",owner,sizeof owner,0))return;
    if(rich_ && f.write((const char*)&h,sizeof h)!=sizeof h)return;
    for(const auto& v:data)if(!v.isEmpty() && f.write(v)!=v.size())return;
    if(!f.commit())return;
    if(!rich_)last_=QString::fromUtf8(data[0]);
    lastWrite_=when;emit shared(true,size);
}
void ClipboardShare::fromGuest(){
    if(!active() || applying_ || !QFileInfo::exists(folder_+in))return;
    auto *cb=QGuiApplication::clipboard();
    if(!rich_){
        QFile f(folder_+in);if(!f.open(QIODevice::ReadOnly))return;
        auto bytes=f.read((1<<20)+1);f.close();f.remove();
        QString text=QString::fromUtf8(bytes);
        if(bytes.isEmpty() || bytes.size()>(1<<20) || text==last_)return;
        last_=text;applying_=true;cb->setText(text);applying_=false;emit shared(false,bytes.size());return;
    }
    TXHeader h{};Parts data;
    if(!take(folder_,h,data) || h.micros<=lastWrite_)return;
    auto m=unpack(data);
    if(!m)return;
    lastWrite_=h.micros;applying_=true;cb->setMimeData(m.release());applying_=false;
    qsizetype bytes=0;for(auto &v:data)bytes+=v.size();
    emit shared(false,bytes);
}
