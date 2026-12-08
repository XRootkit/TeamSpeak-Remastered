#include "NativeAvatar.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <QtCore/QAbstractProxyModel>
#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QThread>
#include <QtCore/QVariant>
#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

namespace {
static_assert(sizeof(void *) == 8, "原生头像读取仅支持经过核验的六十四位客户端");
constexpr DWORD kImageSize = 0x1798000;
constexpr DWORD kTreeVtable = 0x10E8AA0;
constexpr DWORD kConfigRoot = 0x1598090;
constexpr DWORD kClientString = 0x5D4130;
constexpr DWORD kServerString = 0x5D7B20;
constexpr DWORD kFreeMemory = 0x5D10D0;
constexpr qint64 kMaximumAvatarBytes = 8 * 1024 * 1024;

// 以下三个签名由原程序 187050、185120、392FC0 的调用约定及官方 API 26
// 的 getClientVariableAsString/getServerVariableAsString/freeMemory 交叉核对。
// 只读取现有属性；与可能下载文件的 getAvatar/392C80/396300 无关。
using ClientString = unsigned int (__fastcall *)(quint64, quint16, std::size_t, char **);
using ServerString = unsigned int (__fastcall *)(quint64, std::size_t, char **);
using FreeMemory = unsigned int (__fastcall *)(void *);

bool readable(const void *address, std::size_t length) {
    auto cursor = reinterpret_cast<std::uintptr_t>(address);
    if (!cursor || length > (std::numeric_limits<std::uintptr_t>::max)() - cursor) return false;
    const auto end = cursor + length;
    while (cursor < end) {
        MEMORY_BASIC_INFORMATION memory{};
        if (!VirtualQuery(reinterpret_cast<const void *>(cursor), &memory, sizeof(memory)) ||
            memory.State != MEM_COMMIT || (memory.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
        const auto protection = memory.Protect & 0xff;
        if (protection != PAGE_READONLY && protection != PAGE_READWRITE &&
            protection != PAGE_WRITECOPY && protection != PAGE_EXECUTE_READ &&
            protection != PAGE_EXECUTE_READWRITE && protection != PAGE_EXECUTE_WRITECOPY) return false;
        const auto next = reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize;
        if (next <= cursor) return false;
        cursor = next;
    }
    return true;
}

template<typename T> bool readValue(const void *address, T &result) {
    if (!readable(address, sizeof(T))) return false;
    std::memcpy(&result, address, sizeof(T));
    return true;
}

// 只复制已初始化的 Qt 5.15.2 QString 内容，不调用可能写配置的懒初始化 getter。
QString existingString(const void *address) {
    const unsigned char *data = nullptr;
    if (!readValue(address, data) || !readable(data, 24)) return {};
    int length = 0;
    qptrdiff offset = 0;
    if (!readValue(data + 4, length) || !readValue(data + 16, offset) ||
        length <= 0 || length > 32767 || offset < 24 || offset > 1024 * 1024) return {};
    const auto *characters = data + offset;
    if (!readable(characters, std::size_t(length) * sizeof(QChar))) return {};
    return QString(reinterpret_cast<const QChar *>(characters), length);
}

bool sameBytes(const unsigned char *base, DWORD rva, const unsigned char *bytes, std::size_t size) {
    return rva < kImageSize && size <= kImageSize - rva && readable(base + rva, size) &&
        std::memcmp(base + rva, bytes, size) == 0;
}

bool hashFileRange(QFile &file,qint64 offset,qint64 length,const char *expected) {
    if(offset<0 || length<0 || offset>file.size()-length || !file.seek(offset)) return false;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while(length>0) {
        const QByteArray bytes=file.read(qMin<qint64>(length,64*1024));
        if(bytes.isEmpty() || file.error()!=QFile::NoError) return false;
        hash.addData(bytes);length-=bytes.size();
    }
    return hash.result().toHex()==expected;
}

bool resourceWord(const QByteArray &bytes,int offset,quint32 &value) {
    if(offset<0 || offset>bytes.size()-4) return false;
    std::memcpy(&value,bytes.constData()+offset,4);return true;
}

bool originalResourceLeaf(const QByteArray &resources,quint32 type,quint32 expectedRva,int expectedLength,
                          const char *expectedHash,const unsigned char *base) {
    constexpr quint32 resourceRva=23318528;
    constexpr int resourceSize=100916;
    const quint32 path[]={type,1,1033};
    int offset=0;
    for(int level=0;level<3;++level) {
        if(offset<0 || offset>resourceSize-16) return false;
        quint32 counts=0;
        if(!resourceWord(resources,offset+12,counts)) return false;
        const unsigned named=counts&0xffff,ids=counts>>16,count=named+ids;
        if(named!=0 || count!=(level==0?4U:1U) || offset<0 || offset>resourceSize-16-int(count)*8) return false;
        bool found=false;quint32 next=0,previous=0;
        for(unsigned i=0;i<count;++i) {
            quint32 name=0,data=0;
            if(!resourceWord(resources,offset+16+int(i)*8,name) || !resourceWord(resources,offset+20+int(i)*8,data)
                || (name&0x80000000U) || name>65535 || (i>0 && name<=previous)) return false;
            previous=name;
            if(level==0 && name!=3 && name!=14 && name!=16 && name!=24) return false;
            if(name==path[level]) { found=true;next=data; }
        }
        if(!found || bool(next&0x80000000U)!=(level<2)) return false;
        offset=int(next&0x7fffffffU);
    }
    quint32 rva=0,length=0,codePage=0,reserved=0;
    if(offset<0 || offset>resourceSize-16 || !resourceWord(resources,offset,rva)
        || !resourceWord(resources,offset+4,length) || !resourceWord(resources,offset+8,codePage)
        || !resourceWord(resources,offset+12,reserved) || rva!=expectedRva || length!=quint32(expectedLength)
        || codePage!=0 || reserved!=0 || rva<resourceRva || rva-resourceRva>quint32(resourceSize-expectedLength)) return false;
    const QByteArray payload=resources.mid(int(rva-resourceRva),expectedLength);
    if(QCryptographicHash::hash(payload,QCryptographicHash::Sha256).toHex()!=expectedHash
        || !readable(base+rva,std::size_t(expectedLength))) return false;
    return QCryptographicHash::hash(QByteArray::fromRawData(reinterpret_cast<const char *>(base+rva),expectedLength),
        QCryptographicHash::Sha256).toHex()==expectedHash;
}

bool verifiedVisualResourceImage(QFile &file,const unsigned char *base,const IMAGE_NT_HEADERS64 &pe) {
    // 与发布工具共用不可变映像锚；仅图标资源改变不会使原配置目录和头像接口失效。
    // 资源以外的全部字节包含 PE 头、七个非资源节及原加载器，仍逐字节受摘要保护。
    constexpr qint64 fileLength=24635904,resourceOffset=23221248,resourceRawSize=101376,resourceSize=100916;
    if(file.size()!=fileLength
        || !hashFileRange(file,0,resourceOffset,"586ff058c679a7ddd9ed76600893fe31d87f8d0da23f380902f658cbc6f8ebe8")
        || !hashFileRange(file,resourceOffset+resourceRawSize,fileLength-resourceOffset-resourceRawSize,
            "1744f10f1bdc927f787aa8fdb8499ceb2c78084429588058da107dd747ecc2b5")
        || !hashFileRange(file,resourceOffset+resourceSize,resourceRawSize-resourceSize,
            "b12a68ed481373b743288cb8588e5fa2daa93357b9dd759cf218ed731790e3f0")) return false;
    const DWORD headers=pe.OptionalHeader.SizeOfHeaders;
    if(headers==0 || headers>0x1000 || !readable(base,headers) || !file.seek(0)) return false;
    const QByteArray headerBytes=file.read(headers);
    if(headerBytes.size()!=int(headers)) return false;
    const qptrdiff imageBaseOffset=reinterpret_cast<const unsigned char *>(&pe.OptionalHeader.ImageBase)-base;
    if(imageBaseOffset<0 || imageBaseOffset>qptrdiff(headers)-qptrdiff(sizeof(ULONGLONG))) return false;
    ULONGLONG preferredBase=0;
    std::memcpy(&preferredBase,headerBytes.constData()+imageBaseOffset,sizeof(preferredBase));
    if(pe.OptionalHeader.ImageBase!=preferredBase
        && pe.OptionalHeader.ImageBase!=reinterpret_cast<std::uintptr_t>(base)) return false;
    // 正常加载器可能将头中的首选基址改为实际 ASLR 基址；仅规范化已核实的这八字节。
    // 磁盘首选基址仍受完整前缀摘要保护，头部其它每一字节继续与原文件严格相同。
    QByteArray normalizedHeaders(reinterpret_cast<const char *>(base),int(headers));
    std::memcpy(normalizedHeaders.data()+imageBaseOffset,&preferredBase,sizeof(preferredBase));
    if(normalizedHeaders!=headerBytes || !file.seek(resourceOffset)) return false;
    const QByteArray resources=file.read(resourceSize);
    if(resources.size()!=resourceSize) return false;
    return originalResourceLeaf(resources,16,23418028U,752,
        "ba309e29c8bb32c6b8d70e6c28ed7bbb180eb60cad474799587cd90f6bc59ba4",base)
        && originalResourceLeaf(resources,24,23418780U,664,
        "1bc3c9dc735e53a69b5f6888e8d6ffa5ff5be58de9346709fe82b93721e9ceda",base);
}

const unsigned char *knownImage() {
    static const unsigned char *verified = []() -> const unsigned char * {
        if (qstrcmp(qVersion(), "5.15.2") != 0) return nullptr;
        const auto *base = reinterpret_cast<const unsigned char *>(GetModuleHandleW(nullptr));
        if (!readable(base, 0x1000)) return nullptr;
        const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew != 0x158) return nullptr;
        const auto *pe = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + dos->e_lfanew);
        if (pe->Signature != IMAGE_NT_SIGNATURE || pe->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
            pe->FileHeader.TimeDateStamp != 0x650AC282 || pe->OptionalHeader.SizeOfImage != kImageSize ||
            pe->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return nullptr;
        QFile executable(QCoreApplication::applicationFilePath());
        if (!executable.open(QIODevice::ReadOnly)) return nullptr;
        if(!verifiedVisualResourceImage(executable,base,*pe)) {
            // 保留原来已经核验过的旧完整映像兼容分支，不接纳任何其它业务映像。
            if(!executable.seek(0)) return nullptr;
            QCryptographicHash hash(QCryptographicHash::Sha256);
            if(!hash.addData(&executable) || hash.result().toHex()!=QByteArrayLiteral(
                "32df4e23877e33e43e2ace0b206e16714e2b93b6dae60e0ece2d84a6b6abe256")) return nullptr;
        }
        constexpr unsigned char client[] = {0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x56,0x41,0x57};
        constexpr unsigned char server[] = {0x40,0x55,0x53,0x56,0x57,0x41,0x56,0x41,0x57};
        constexpr unsigned char release[] = {0x48,0x83,0xEC,0x28,0xFF,0x15,0x7E,0xBF,0x91,0,0x33,0xC0};
        constexpr unsigned char constructor[] = {0x48,0x8B,0x83,0xC8,0,0,0,0x48,0x89,0x47,0x10};
        if (!sameBytes(base, kClientString, client, sizeof(client)) ||
            !sameBytes(base, kServerString, server, sizeof(server)) ||
            !sameBytes(base, kFreeMemory, release, sizeof(release)) ||
            !sameBytes(base, 0x55EAE6, constructor, sizeof(constructor))) return nullptr;
        const void *dataMethod = nullptr;
        if (!readValue(base + 0x10E8B28, dataMethod) || dataMethod != base + 0x560FE0) return nullptr;
        return base;
    }();
    return verified;
}

QByteArray copyNativeString(char *text, unsigned int error, FreeMemory release) {
    QByteArray result;
    if (!error && text) {
        int length = 0;
        // 只读取公开 UID 和头像摘要，限制长度，不遍历无界原生字符串。
        while (length <= 1024 && readable(text + length, 1) && text[length]) ++length;
        if (length <= 1024 && readable(text + length, 1) && !text[length]) result = QByteArray(text, length);
    }
    if (text) release(text);
    return result;
}

QByteArray clientProperty(const unsigned char *base, quint64 handler, quint16 client, std::size_t flag) {
    char *text = nullptr;
    const auto error = reinterpret_cast<ClientString>(const_cast<unsigned char *>(base + kClientString))(
        handler, client, flag, &text);
    return copyNativeString(text, error,
        reinterpret_cast<FreeMemory>(const_cast<unsigned char *>(base + kFreeMemory)));
}

QByteArray serverIdentifier(const unsigned char *base, quint64 handler) {
    char *text = nullptr;
    const auto error = reinterpret_cast<ServerString>(const_cast<unsigned char *>(base + kServerString))(
        handler, 0, &text);
    return copyNativeString(text, error,
        reinterpret_cast<FreeMemory>(const_cast<unsigned char *>(base + kFreeMemory)));
}

QByteArray avatarName(const QByteArray &identifier) {
    // 原 392FC0 -> 5DA820 -> 7CAC50：Base64 解码二十字节 UID，
    // 按先高后低半字节映射常量 114F700 的 abcdefghijklmnop。
    const auto decoded = QByteArray::fromBase64Encoding(identifier, QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded || decoded.decoded.size() != 20) return {};
    QByteArray name("avatar_");
    name.reserve(47);
    for (const auto character : decoded.decoded) {
        const auto value = static_cast<unsigned char>(character);
        name.append(char('a' + (value >> 4)));
        name.append(char('a' + (value & 15)));
    }
    return name;
}

bool validDigest(const QByteArray &digest) {
    if (digest.size() != 32) return false;
    for (const auto character : digest) {
        if (!((character >= '0' && character <= '9') || (character >= 'a' && character <= 'f'))) return false;
    }
    return true;
}

bool localConfigRoot(const QString &root) {
    if(root.size()<3 || root.contains(QChar::Null) || root.at(1)!=QLatin1Char(':') ||
        (root.at(2)!=QLatin1Char('/') && root.at(2)!=QLatin1Char('\\'))) return false;
    const QChar drive=root.at(0).toLower();
    return drive>=QLatin1Char('a') && drive<=QLatin1Char('z');
}

QString cachedDiskAvatar(const QString &configRoot, const QByteArray &server,
                         const QByteArray &client, const QByteArray &digest) {
    if (!localConfigRoot(configRoot) || server.isEmpty() ||
        server.size() > 512 || !validDigest(digest)) return {};
    const auto name = avatarName(client);
    if (name.isEmpty()) return {};
    // 原 184C30：服务器 UID 的 UTF-8 再 Base64，仅将斜杠改为下划线。
    // 原 helper 会 mkpath，因此这里仅复现路径计算，不调用该 helper。
    QByteArray serverDirectory = server.toBase64();
    serverDirectory.replace('/', '_');
    const QString path = QDir(configRoot).filePath(QStringLiteral("cache/") +
        QString::fromLatin1(serverDirectory) + QStringLiteral("/clients/") + QString::fromLatin1(name));
    const QFileInfo before(path);
    if (!before.isFile() || !before.isReadable() || before.size() <= 0 || before.size() > kMaximumAvatarBytes) return {};
    const QString absolute = before.canonicalFilePath();
    if (absolute.isEmpty()) return {};
    struct Verification { QByteArray digest; qint64 size = 0; QDateTime modified,changed; };
    static QHash<QString, Verification> verifiedFiles;
    const auto previous = verifiedFiles.constFind(absolute);
    if (previous != verifiedFiles.cend() && previous->digest == digest &&
        previous->size == before.size() && previous->modified == before.lastModified() &&
        previous->changed == before.metadataChangeTime()) return absolute;
    QFile file(absolute);
    if (!file.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash hash(QCryptographicHash::Md5);
    // 即使文件在元数据检查后增长，单次读取也保持上限，避免在界面线程无限追读。
    const QByteArray bytes=file.read(kMaximumAvatarBytes+1);
    if(bytes.isEmpty() || bytes.size()>kMaximumAvatarBytes || file.error()!=QFile::NoError) return {};
    hash.addData(bytes);
    if (hash.result().toHex() != digest) return {};
    const QFileInfo after(absolute);
    if (after.size() != before.size() || after.lastModified() != before.lastModified() ||
        after.metadataChangeTime()!=before.metadataChangeTime()) return {};
    if (verifiedFiles.size() >= 512) verifiedFiles.clear();
    verifiedFiles.insert(absolute, Verification{digest,before.size(),before.lastModified(),before.metadataChangeTime()});
    return absolute;
}
}

QString nativeUserAvatarPath(const QModelIndex &index,QByteArray *avatarDigest) {
    if(avatarDigest) avatarDigest->clear();
    const auto *application = QCoreApplication::instance();
    if (!application || QThread::currentThread() != application->thread() || !index.isValid()) return {};
    const auto *base = knownImage();
    if (!base) return {};
    QModelIndex source = index;
    for (int depth = 0; depth < 8; ++depth) {
        const auto *proxy = qobject_cast<const QAbstractProxyModel *>(source.model());
        if (!proxy) break;
        source = proxy->mapToSource(source);
        if (!source.isValid()) return {};
    }
    const auto *model = source.model();
    const void *vtable = nullptr;
    if (!model || model->thread() != application->thread() ||
        !readValue(model, vtable) || vtable != base + kTreeVtable) return {};
    // TreeModel::data 560FE0：256 为节点种类，257 为原 clientID；258 是显示名而非 UID。
    bool typeOk = false;
    if (source.data(Qt::UserRole).toInt(&typeOk) != 2 || !typeOk) return {};
    bool idOk = false;
    const auto identifier = source.data(Qt::UserRole + 1).toULongLong(&idOk);
    if (!idOk || !identifier || identifier > 0xffff) return {};
    quint64 handler = 0;
    // 55EAB0 构造函数从真实 backend+C8 复制到 model+10，不能使用当前活动服务器替代。
    if (!readValue(reinterpret_cast<const unsigned char *>(model) + 0x10, handler) || !handler) return {};
    const QByteArray digest = clientProperty(base, handler, quint16(identifier), 41).toLower();
    if (!validDigest(digest)) return {};
    const QByteArray client = clientProperty(base, handler, quint16(identifier), 0);
    if (client.isEmpty()) return {};
    const QByteArray server = serverIdentifier(base, handler);
    const QString configRoot = existingString(base + kConfigRoot);
    // 不读昵称、不扫描其它服务器、不补造索引、不发网络请求、不写业务或磁盘状态。
    const QString path=cachedDiskAvatar(configRoot,server,client,digest);
    if(!path.isEmpty() && avatarDigest) *avatarDigest=digest;
    return path;
}

QString nativeAvatarCacheRoot() {
    const auto *application = QCoreApplication::instance();
    if (!application || QThread::currentThread() != application->thread()) return {};
    const auto *base = knownImage();
    if (!base) return {};
    const QString configRoot = existingString(base + kConfigRoot);
    if (!localConfigRoot(configRoot)) return {};
    return QDir::cleanPath(QDir(configRoot).filePath(QStringLiteral("cache")));
}

QImage antialiasedRoundedImage(const QImage &source,qreal logicalRadius,qreal devicePixelRatio) {
    if(source.isNull() || source.width()>8192 || source.height()>8192 || qint64(source.width())*source.height()>8*1024*1024
        || !std::isfinite(logicalRadius) || logicalRadius<0 || !std::isfinite(devicePixelRatio)
        || devicePixelRatio<=0 || devicePixelRatio>16) return {};
    if(logicalRadius==0) return source;
    QImage rounded=source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QImage mask(source.size(),QImage::Format_ARGB32_Premultiplied);
    if(rounded.isNull() || mask.isNull()) return {};
    rounded.setDevicePixelRatio(1);
    mask.fill(Qt::transparent);
    {
        QPainter painter(&mask);painter.setRenderHint(QPainter::Antialiasing,true);
        painter.setPen(Qt::NoPen);painter.setBrush(Qt::white);
        const qreal radius=qMin(logicalRadius*devicePixelRatio,qMin(source.width(),source.height())/2.0);
        painter.drawRoundedRect(QRectF(0,0,source.width(),source.height()),radius,radius);
    }
    {
        // 整张透明蒙版参与合成，圆角外部也会清零，不会留下原硬裁剪的实色角或黑晕。
        QPainter painter(&rounded);painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        painter.drawImage(QPoint(),mask);
    }
    rounded.setDevicePixelRatio(source.devicePixelRatioF());
    return rounded;
}

QImage antialiasedGlassImage(const QImage &source,qreal logicalRadius,qreal devicePixelRatio) {
    QImage image=antialiasedRoundedImage(source,logicalRadius,devicePixelRatio);
    if(image.isNull() || logicalRadius==0) return image;
    const qreal originalRatio=image.devicePixelRatioF();
    image.setDevicePixelRatio(1);
    const qreal radius=qMin(logicalRadius*devicePixelRatio,qMin(image.width(),image.height())/2.0);
    const QRectF bounds(0,0,image.width(),image.height());
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing,true);
        // 只在已有照片的透明覆盖内合成，圆角外不产生阴影、白缝或额外不透明像素。
        painter.setCompositionMode(QPainter::CompositionMode_SourceAtop);
        painter.setBrush(Qt::NoBrush);
        const qreal inner=0.65*devicePixelRatio;
        painter.setPen(QPen(QColor(35,40,48,14),1.3*devicePixelRatio));
        painter.drawRoundedRect(bounds.adjusted(inner,inner,-inner,-inner),qMax(qreal(0),radius-inner),qMax(qreal(0),radius-inner));
        QLinearGradient highlight(0,0,0,image.height());
        highlight.setColorAt(0,QColor(255,255,255,58));
        highlight.setColorAt(1,QColor(255,255,255,20));
        const qreal rim=0.35*devicePixelRatio;
        painter.setPen(QPen(QBrush(highlight),0.5*devicePixelRatio));
        painter.drawRoundedRect(bounds.adjusted(rim,rim,-rim,-rim),qMax(qreal(0),radius-rim),qMax(qreal(0),radius-rim));
    }
    image.setDevicePixelRatio(originalRatio);
    return image;
}
