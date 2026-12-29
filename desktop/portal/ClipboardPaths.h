// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QDir>
#include <QFileInfo>
#include <QUrl>
#include <QByteArray>
#include <sys/stat.h>

// Both sides refer to the same files. Never materialize a file or forward
// arbitrary URLs. The mounted view enforces Finder's Linux visibility policy.
namespace TuxPaths {
inline bool under(const QString &path,const QString &base){
    return !base.isEmpty() && (path==base || path.startsWith(base+'/'));
}
inline bool tangible(const QString &path){
    struct stat st;
    if(stat(QFile::encodeName(path).constData(),&st))return false;
    return S_ISDIR(st.st_mode)||S_ISREG(st.st_mode);
}
inline QByteArray translate(const QByteArray &list,bool toMac) {
    if(list.isEmpty() || list.size()>1024*1024 || list.contains('\0') || list.count('\n')>4096)return {};
    const QString root=qEnvironmentVariable("TUX_MAC_ROOT");
    const QString mount=qEnvironmentVariable("TUX_LINUX_MOUNT");
    const QString volume=QStringLiteral("/Volumes/Linux");
    auto validBase=[](const QString &s){return s.size()>1 && s.startsWith('/') && QDir::cleanPath(s)==s && QFileInfo(s).canonicalFilePath()==s;};
    if(!validBase(root))return {};
    const bool mounted=validBase(mount);
    QByteArray out;
    for(QByteArray item:list.split('\n')){
        if(item.endsWith('\r'))item.chop(1);
        if(item.startsWith('#') || item.isEmpty())continue;
        if(item.size()>16384 || item.contains('\r'))return {};
        const QUrl url=QUrl::fromEncoded(item,QUrl::StrictMode);
        if(!url.isValid() || !url.isLocalFile() || url.hasQuery() || url.hasFragment() ||
           (!url.authority().isEmpty() && url.authority()!="localhost"))return {};
        const QString path=QDir::cleanPath(url.path(QUrl::FullyDecoded));
        if(path.size()<2 || path.size()>4095 || !path.startsWith('/') || path.startsWith("//") || path.contains(QChar::Null) ||
           url.path().split('/').contains(".."))return {};
        QString target;
        if((toMac && under(path,root)) || (!toMac && !under(path,volume))){
            const QString guest=toMac ? path.mid(root.size()) : path;
            if(!under(guest,"/Users/darwin") && !under(guest,"/Users/Shared") && !under(guest,"/Applications"))return {};
            const QString physical=root+guest;
            if(!under(QFileInfo(physical).canonicalFilePath(),root) || !tangible(physical))return {};
            target=toMac ? guest : physical;
        }else{
            const QString host=toMac ? path : path.mid(volume.size());
            if(!mounted || host.size()<2 || !host.startsWith('/') || under(host,root) || under(host,mount))return {};
            // An unavailable, excluded or broken path fails the entire list
            // instead of pasting a partial file selection or its text label.
            struct stat projected{},local{};
            if(lstat(QFile::encodeName(mount+host).constData(),&projected) ||
               lstat(QFile::encodeName(host).constData(),&local) ||
               !(S_ISREG(projected.st_mode)||S_ISDIR(projected.st_mode)) ||
               ((local.st_mode&S_IFMT)!=(projected.st_mode&S_IFMT)))return {};
            target=toMac ? volume+host : host;
        }
        out+=QUrl::fromLocalFile(target).toEncoded()+"\r\n";
        if(out.size()>1024*1024)return {};
    }
    return out;
}
}
inline QByteArray hostToMacUrls(const QByteArray &list){return TuxPaths::translate(list,true);}
inline QByteArray macToHostUrls(const QByteArray &list){return TuxPaths::translate(list,false);}
