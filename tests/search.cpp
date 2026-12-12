#include "library/directory.h"
#include "metadata/export.h"
#include "search/libraryindex.h"
#include "search/query.h"
#include "search/searchfields.h"
#include "storage/usertags.h"
#include "ui/filefiltermodel.h"
#include "ui/filemodel.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFuture>
#include <QItemSelection>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <thread>

namespace {

bool exerciseSyntax()
{
    using namespace somium;
    const auto file = searchFile({QStringLiteral("/Music/SoundBits/Sci-FiWhoosh_0007.OGG"), 1024000, 0});
    SearchMetadata metadata;
    metadata.descriptions = {QStringLiteral("scrapes, \"金属\"")};
    metadata.originators = {QStringLiteral("pro tools")};
    metadata.artists = {QStringLiteral("müller")};
    metadata.tags = metadata.descriptions + metadata.originators + metadata.artists;
    metadata.channels = 2;
    metadata.sampleRate = 96000;
    metadata.duration = 2025;
    metadata.bpm = 123;
    QString error;
    const auto complex = Query::parse(uR"(scifi 0007 desc:"scrapes, \"金属\"" orig:"Pro Tools" ext:ogg
        parent:soundbits hz:>=96khz ch:2 dur:1s..3s size:<2mib -bits:16 -name:music artist:MÜLLER)", error);
    const auto missing = Query::parse(u"bits:16", error);
    const auto near = Query::parse(u"ext:og", error);
    const auto wrong = Query::parse(u"dur:3s..1s", error);
    const bool invalidRange = !wrong && !error.isEmpty();
    const auto patterns = Query::parse(uR"re((name:Sci*000?.ogg | name:music) name:/whoosh_\d{4}/ -(rain | snow) has:desc bpm:120..125)re", error);
    const auto fuzzy = Query::parse(u"~scrapess", error);
    const auto invalidGroup = Query::parse(u"foo|(bar|)", error);
    const auto invalidQuote = Query::parse(u"desc:\"unclosed", error);
    const bool invalidSyntax = !invalidGroup && !invalidQuote && !error.isEmpty();
    MediaProperties properties;
    properties.durationMs = 860;
    properties.tags = {{QStringLiteral("description"), {}, QStringLiteral("Granular movement and rust")},
                       {QStringLiteral("initial_key"), {}, QStringLiteral("F#  minor")}};
    const auto inferred = searchMetadata(properties, QStringLiteral("/samples/Archival/FieldKit/SFXDoor17.wav"));
    const auto virtualTags = Query::parse(u"tag:door tag:granular tag:subsecond -tag:17", error);
    // Folder names no longer become keywords, so tag: and a bare word both stop
    // at the file itself.
    const auto folderTag = Query::parse(u"tag:archival", error);
    const auto musicalKey = Query::parse(uR"(has:key key:"f# minor" -key:"F# major")", error);
    return complex && complex->usesMetadata() && complex->matches(file, &metadata) && !complex->matches(file)
        && missing && !missing->matches(file, &metadata) && near && !near->matches(file)
        && patterns && patterns->matches(file, &metadata) && fuzzy && fuzzy->matches(file, &metadata)
        && invalidRange && invalidSyntax && virtualTags && virtualTags->matches(file, &inferred)
        && folderTag && !folderTag->matches(file, &inferred)
        && musicalKey && musicalKey->usesMetadata() && musicalKey->matches(file, &inferred)
        && !musicalKey->matches(file, &metadata);
}

bool exercisePinyin()
{
    using namespace somium;
    QString error;
    const auto file = searchFile({QStringLiteral("/音乐/北京欢迎你 长城 现场.wav"), 1000, 0});
    const auto ascii = searchFile({QStringLiteral("/Music/Beijing.wav"), 1, 0});
    const auto full = Query::parse(u"changcheng", error);
    const auto initials = Query::parse(u"bj", error);
    const auto quoted = Query::parse(u"\"beijing\"", error);
    const auto negative = Query::parse(u"-changcheng", error);
    const auto tagged = Query::parse(u"fengsheng", error);
    SearchMetadata metadata;
    metadata.tags = {QStringLiteral("风声")};
    if (!full || !full->matches(file) || !initials || !initials->matches(file)
        || !quoted || quoted->matches(file) || !negative || negative->matches(file)
        || !initials || initials->matches(ascii) || !tagged || !tagged->matches(file, &metadata)
        || tagged->matches(file))
        return false;

    // A bare term answers for the file's name, never for the folders above it.
    // The initials of 净光山晨景 spell jgs, which must not pull in its tracks.
    const auto nested = searchFile({QStringLiteral(
        "/home/zsig/Music/SATBTemp/净光山晨景 OLD/20261016072756-58d8749fcc-n-a_SATB_choir_mt_3_tenor_[mvsep.com].flac"),
        1000, 0});
    const auto nestedMetadata = searchMetadata({}, nested.path);
    const auto bare = Query::parse(u"jgs", error);
    const auto pathField = Query::parse(u"path:jgs", error);
    const auto parentField = Query::parse(u"parent:jgs", error);
    const auto latinBare = Query::parse(u"satbtemp", error);
    const auto latinPath = Query::parse(u"path:satbtemp", error);
    const auto latinParent = Query::parse(u"parent:satbtemp", error);
    const auto named = searchFile({QStringLiteral("/Music/净光山晨景/jgs_intro.wav"), 1000, 0});
    return bare && !bare->matches(nested, &nestedMetadata) && bare->matches(named)
        && pathField && pathField->matches(nested) && parentField && parentField->matches(nested)
        && latinBare && !latinBare->matches(nested, &nestedMetadata) && latinPath && latinPath->matches(nested)
        && latinParent && !latinParent->matches(nested);
}

bool exerciseInspectorSearch()
{
    using namespace somium;
    const QString description = QStringLiteral("Scratch: \"金属\" | C:\\Foley *?");
    const auto filter = metadataSearchTerm({QStringLiteral("description"), {}, description});
    QString error;
    const auto queryText = Query::appendFilter(u"name:scrape | name:bang", filter, error);
    const auto query = Query::parse(queryText, error);
    const auto duration = metadataSearchTerm({QStringLiteral("duration"), {}, 1200});
    const auto rate = metadataSearchTerm({QStringLiteral("hz"), {}, 96000});
    const auto typedText = Query::appendFilter(duration, rate, error);
    const auto typed = Query::parse(typedText, error);
    if (!query || queryText != QStringLiteral("(name:scrape | name:bang) ") + filter
        || !typed || typedText != u"dur:1200ms hz:96000")
        return false;
    const auto scrape = searchFile({QStringLiteral("/Sounds/Scrape.wav"), 100, 0});
    const auto bang = searchFile({QStringLiteral("/Sounds/Bang.wav"), 100, 0});
    MediaProperties properties;
    properties.sampleRate = 96000;
    properties.durationMs = 1200;
    properties.tags = {{QStringLiteral("description"), {}, description}};
    const auto metadata = searchMetadata(properties);
    const auto incomplete = Query::appendFilter(u"desc:\"", rate, error);
    return query->matches(scrape, &metadata) && query->matches(bang, &metadata) && !query->matches(scrape)
        && typed->matches(bang, &metadata) && incomplete.isEmpty() && !error.isEmpty();
}

bool exercisePresentation()
{
    using namespace somium;
    FileModel source;
    FileFilterModel filter(&source, nullptr);
    source.setFiles({
        {QStringLiteral("/samples/Metal.wav"), 1, 0},
        {QStringLiteral("/samples/Music.mp3"), 2, 0},
        {QStringLiteral("/samples/Room.wav"), 3, 0},
        {QStringLiteral("/samples/Scrape.wav"), 4, 0},
    });
    QString error;
    const auto query = Query::parse(u"ext:wav -name:room", error);
    if (!query)
        return false;
    filter.setQuery(*query);
    if (filter.rowCount() != 2 || filter.matchCount() != 2 || filter.matchIndex(1).data().toString() != u"Scrape.wav")
        return false;
    filter.setDimmed(true);
    if (filter.rowCount() != 4 || filter.matchCount() != 2
        || !filter.index(1, 0).data(FileFilterModel::dimmedRole).toBool()
        || filter.adjacentMatch(filter.index(0, 0), true).row() != 3
        || filter.adjacentMatch(filter.index(3, 0), false).row() != 0
        || filter.matchingSelection().indexes().size() != 2 * filter.columnCount())
        return false;
    source.setFiles({{QStringLiteral("/samples/Door.wav"), 1, 0}, {QStringLiteral("/samples/Room.wav"), 2, 0}});
    if (filter.matchCount() != 1 || filter.matchIndex(0).data().toString() != u"Door.wav")
        return false;
    filter.setDimmed(false);
    if (filter.rowCount() != 1 || filter.matchCount() != 1)
        return false;

    // A tooltip reveals the full text of the hovered column, not the file path.
    SearchMetadata metadata;
    metadata.description = QStringLiteral("A long description the column cannot fit");
    metadata.cachedFields.append({QStringLiteral("title"), QStringLiteral("Title"),
                                  QStringLiteral("A long title the column elides"), false});
    source.setMetadata({metadata, {}});
    const auto tooltip = [&source](FileModel::Column column) {
        return source.index(0, column).data(Qt::ToolTipRole).toString();
    };
    return tooltip(FileModel::Title) == u"A long title the column elides"
        && tooltip(FileModel::Description) == metadata.description
        && tooltip(FileModel::Name) == u"Door.wav"
        && tooltip(FileModel::Album) == u"/samples/Door.wav";
}

bool exerciseVolume()
{
    using namespace somium;
    FileModel source;
    FileFilterModel filter(&source, nullptr);
    QList<AudioFile> files;
    constexpr int rowCount = 100'000;
    files.reserve(rowCount);
    for (int row = 0; row < rowCount; ++row)
        files.append({QStringLiteral("/samples/Library%1/MetalScrape_%2.%3").arg(row / 100).arg(row)
            .arg(row % 2 == 0 ? QStringLiteral("wav") : QStringLiteral("flac")), 200, 0});
    source.setFiles(std::move(files));
    if (filter.rowCount() != rowCount)
        return false;

    QElapsedTimer timer;
    timer.start();
    QString error;
    auto query = Query::parse(u"name:metalscrape ext:wav size:200", error);
    if (!query)
        return false;
    filter.setQuery(std::move(*query));
    const bool correct = filter.matchCount() == rowCount / 2 && filter.rowCount() == rowCount / 2;
    qInfo("100,000-row in-memory query and proxy update took %.2f ms", timer.nsecsElapsed() / 1e6);
    return correct;
}

bool exerciseVolumeLocations()
{
    using namespace somium;
    // A GVFS share is a directory inside the runtime mount, so the share has to
    // win the longest-prefix test. Otherwise every indexed file below it would
    // resolve to the runtime mount, which has no identity, and the root would
    // fall back to tracking a plain path.
    const LibraryVolumes volumes{
        {QStringLiteral("linux:/run/user/1000"), QStringLiteral("/run/user/1000"), QStringLiteral("/")},
        {QStringLiteral("linux:remote:gvfs:0f1e"),
         QStringLiteral("/run/user/1000/gvfs/sftp:host=nas,user=me"), QStringLiteral("/")},
    };
    const auto share = QStringLiteral("/run/user/1000/gvfs/sftp:host=nas,user=me");
    const auto location = libraryVolumeForPath(volumes, share + QStringLiteral("/Sound/Drums"));
    if (location != VolumeLocation{QStringLiteral("linux:remote:gvfs:0f1e"), QStringLiteral("Sound/Drums")})
        return false;
    if (libraryVolumeForPath(volumes, share) != VolumeLocation{QStringLiteral("linux:remote:gvfs:0f1e"), QStringLiteral(".")})
        return false;
    if (!validVolumeLocation(location))
        return false;

    // What the platform reports has to be usable as a volume table: one record
    // per mount point, absolute paths, and identities the profile can store.
    // Windows mounts are drive roots such as C:/, so the check asks the platform
    // what an absolute path is rather than assuming a leading slash.
    QSet<QString> seen;
    for (const auto &volume : mountedLibraryVolumes()) {
        if (!QDir::isAbsolutePath(volume.mountPath) || seen.contains(volume.mountPath))
            return false;
        if (!volume.identity.isEmpty() && !validVolumeLocation({volume.identity, QStringLiteral("probe")}))
            return false;
        seen.insert(volume.mountPath);
    }
    return !seen.isEmpty();
}

bool exerciseFolderCache()
{
    using namespace somium;
    const QTemporaryDir workspace;
    const QDir root(workspace.path());
    if (!workspace.isValid() || !root.mkpath(QStringLiteral("source/nested")))
        return false;
    const auto folder = root.filePath(QStringLiteral("source"));
    const auto asset = root.filePath(QStringLiteral("source/nested/Metal2.wav"));
    const auto database = root.filePath(QStringLiteral("profile/folders.sqlite"));
    const auto writeWave = [&asset](quint32 rate) {
        auto bytes = QByteArray::fromHex("524946462800000057415645666d7420100000000100010080bb00000077010002001000"
                                       "646174610400000000000000");
        qToLittleEndian(rate, bytes.data() + 24);
        qToLittleEndian(rate * 2, bytes.data() + 28);
        QFile file(asset);
        return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size();
    };
    const auto cached = [&](bool recursive) {
        QPromise<DirectoryListing> promise;
        promise.start();
        loadFolderListing(promise, database, folder, recursive);
        promise.finish();
        return promise.future().result();
    };
    const auto save = [&](const QList<AudioFile> &files, bool recursive, bool force) {
        QPromise<QList<SearchMetadata>> promise;
        promise.start();
        cacheFolderMetadata(promise, database, folder, recursive, files, {}, QStringLiteral("en"), {}, force);
        promise.finish();
        return promise.future().result();
    };
    if (!writeWave(48000) || cached(true).cacheHit)
        return false;
    QPromise<DirectoryListing> listing;
    listing.start();
    auto future = listing.future();
    future.suspend();
    std::thread worker([&] {
        listDirectory(listing, folder, true);
        listing.finish();
    });
    QElapsedTimer deadline;
    deadline.start();
    while (!future.isSuspended() && !future.isFinished() && deadline.elapsed() < 2000)
        QThread::msleep(1);
    const bool paused = future.isSuspended() && future.resultCount() == 0;
    future.resume();
    worker.join();
    const auto basic = future.result();
    if (!paused || basic.files.size() != 1 || basic.files.first().path != asset || !basic.metadata.isEmpty()
        || QFile::exists(database))
        return false;
    const auto expectRate = [](const QList<SearchMetadata> &rows, int rate) {
        return rows.size() == 1 && rows.constFirst().sampleRate == rate;
    };
    if (!expectRate(save(basic.files, true, false), 48000) || !writeWave(96000)
        || !expectRate(save(basic.files, true, false), 48000) || !expectRate(save(basic.files, true, true), 96000)
        || !QFile::remove(asset))
        return false;
    const auto snapshot = cached(true);
    if (!snapshot.fromCache || !snapshot.cacheHit || snapshot.files.size() != 1 || snapshot.files.first().path != asset
        || snapshot.searchRows.size() != 1 || !expectRate(snapshot.metadata, 96000) || cached(false).cacheHit)
        return false;
    QPromise<MetadataExport> copy;
    copy.start();
    exportMetadata(copy, snapshot.files, MetadataFormat::Tsv, MetadataScope::VisibleColumns,
        {QStringLiteral("hz")}, false, {}, QStringLiteral("en"), {}, {snapshot.metadata.constFirst().cachedFields});
    copy.finish();
    if (copy.future().result().text.trimmed() != u"96000")
        return false;
    save({}, false, true);
    const auto empty = cached(false);
    return empty.cacheHit && empty.files.isEmpty() && cached(true).files.size() == 1;
}

bool exerciseIndex()
{
    using namespace somium;
    const QTemporaryDir workspace;
    const QDir root(workspace.path());
    if (!workspace.isValid() || !root.mkpath(QStringLiteral("first/nested")) || !root.mkpath(QStringLiteral("second")))
        return false;
    const auto first = root.filePath(QStringLiteral("first"));
    const auto nested = root.filePath(QStringLiteral("first/nested"));
    const auto second = root.filePath(QStringLiteral("second"));
    const auto needle = QStringLiteral("first/nested/Sci-FiWhoosh_0007.wav");
    const auto write = [&root](const QString &path) {
        auto bytes = QByteArray::fromHex("524946462800000057415645666d7420100000000100010080bb00000077010002001000"
                                         "646174610400000000000000");
        if (path.contains(u"Whoosh")) {
            const auto id3 = QByteArray::fromHex("49443303000000000014544b45590000000a00000346")
                + QByteArrayLiteral("#  minor");
            bytes.append("id3 ");
            const auto offset = bytes.size();
            bytes.resize(offset + 4);
            qToLittleEndian<quint32>(id3.size(), bytes.data() + offset);
            bytes.append(id3);
            if (bytes.size() % 2)
                bytes.append('\0');
        } else {
            bytes.append(QByteArray::fromHex("616369641800000002000000370000800000000008000000080007000000f742"));
            const QByteArray description("Soundminer scrape");
            auto sndm = QByteArray::fromHex("534e444d0000000000000000a964657300000000");
            qToLittleEndian(quint32(12 + description.size()), sndm.data() + 4);
            qToBigEndian(quint32(12 + description.size()), sndm.data() + 8);
            qToBigEndian(quint16(description.size()), sndm.data() + 16);
            sndm += description;
            if (sndm.size() % 2)
                sndm.append('\0');
            bytes += sndm;
        }
        qToLittleEndian<quint32>(bytes.size() - 8, bytes.data() + 4);
        QFile file(root.filePath(path));
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
    };
    const auto loop = QStringLiteral("second/金属 SciFiWhizz.wav");
    if (!write(needle) || !write(loop))
        return false;
    const auto indexPath = root.filePath(QStringLiteral("profile/library.sqlite"));
    const auto userTagPath = root.filePath(QStringLiteral("profile/user-tags.sqlite"));
    const auto update = [&](const QStringList &roots) {
        QPromise<IndexState> promise;
        promise.start();
        updateLibraryIndex(promise, indexPath, roots, {}, QStringLiteral("en"), userTagPath);
        promise.finish();
        const auto state = promise.future().result();
        if (!state.error.isEmpty())
            qCritical().noquote() << state.error;
        return state;
    };
    const auto search = [&indexPath](QStringView input, int limit = 10, int offset = 0) {
        QString error;
        const auto query = Query::parse(input, error);
        if (!query)
            return IndexResult{error, {}, {}, false};
        QPromise<IndexResult> promise;
        promise.start();
        searchLibraryIndex(promise, indexPath, *query, limit, offset);
        promise.finish();
        const auto found = promise.future().result();
        if (!found.error.isEmpty())
            qCritical().noquote() << found.error;
        return found;
    };
    if (update({first, nested, second}).files != 2)
        return false;
    QString tagError;
    const auto needlePath = root.filePath(needle);
    if (!changeUserTags(userTagPath, {needlePath}, {QStringLiteral("Foley Kit"), QStringLiteral("foley kit"),
                                                  QStringLiteral("录音")}, false, tagError)
        || loadUserTags(userTagPath, tagError, needlePath).value(needlePath).size() != 2 || !tagError.isEmpty()
        || update({first, nested, second}).files != 2)
        return false;
    const auto known = userTagNames(userTagPath, tagError);
    const auto selectedTags = loadUserTagsForPaths(userTagPath, {needlePath, root.filePath(loop)}, tagError);
    if (!tagError.isEmpty() || !known.contains(QStringLiteral("Foley Kit")) || !known.contains(QStringLiteral("录音"))
        || selectedTags.size() != 1 || selectedTags.value(needlePath).size() != 2)
        return false;
    const auto userQuery = uR"(tag:"Foley Kit" tag:录音)";
    if (search(userQuery).files.size() != 1)
        return false;
    QPromise<QList<SearchMetadata>> folderPromise;
    folderPromise.start();
    const AudioFile asset{needlePath, 44, 0};
    const AudioFile loopAsset{root.filePath(loop), QFileInfo(root.filePath(loop)).size(), 0};
    inspectDirectory(folderPromise, {asset, loopAsset}, {}, QStringLiteral("en"), userTagPath);
    folderPromise.finish();
    const auto folderTags = folderPromise.future().result();
    const auto parsed = Query::parse(userQuery, tagError);
    const auto loopQuery = uR"(bpm:123..124 key:G desc:"Soundminer scrape")";
    const auto parsedLoop = Query::parse(loopQuery, tagError);
    const auto indexedLoop = search(loopQuery);
    if (!parsed || !parsedLoop || folderTags.size() != 2 || !parsed->matches(searchFile(asset), &folderTags.constFirst())
        || !parsedLoop->matches(searchFile(loopAsset), &folderTags.constLast())
        || indexedLoop.files.size() != 1 || indexedLoop.files.constFirst().path != loopAsset.path)
        return false;
    if (!changeUserTags(userTagPath, {needlePath}, {QStringLiteral("FOLEY KIT")}, true, tagError)
        || update({first, nested, second}).files != 2 || !search(userQuery).files.isEmpty()
        || search(u"tag:录音").files.size() != 1)
        return false;
    const auto before = loadUserTags(userTagPath, tagError);
    if (changeUserTags(userTagPath, {needlePath, QStringLiteral("relative.wav")}, {QStringLiteral("rollback")}, false, tagError)
        || tagError.isEmpty())
        return false;
    tagError.clear();
    if (loadUserTags(userTagPath, tagError) != before || !tagError.isEmpty())
        return false;
    const auto hit = search(u"scifi ext:wav hz:48000 -music");
    const auto keyHit = search(uR"(key:"F# minor")");
    const auto page = search(u"scifi", 1);
    const auto next = search(u"scifi", 1, 1);
    if (hit.files.size() != 2 || hit.metadata.size() != 2 || hit.metadata.at(0).sampleRate != 48000
        || keyHit.files.size() != 1 || keyHit.files.first().path != needlePath
        || search(u"金属").files.size() != 1 || search(u"ext:wa").files.size() != 0
        || search(u"(whoosh | whizz) hz:48000").files.size() != 2
        || search(u"tag:whoosh tag:subsecond").files.size() != 1
        || page.files.size() != 1 || !page.hasMore || next.files.size() != 1 || next.hasMore
        || page.files.first().path == next.files.first().path)
        return false;
    if (!QDir(first).rename(QStringLiteral("nested"), QStringLiteral("moved")) || update({first, nested, second}).files != 3)
        return false;
    const auto offline = update({first, nested, second});
    if (offline.offlineRoots != QStringList{nested} || search(u"whoosh").files.size() != 2)
        return false;
    if (update({first, second}).files != 2 || search(u"parent:nested").files.size() != 0)
        return false;
    return update({}).files == 0 && search(u"scifi").files.isEmpty();
}

bool exerciseRemountedIndex()
{
    using namespace somium;
    const QTemporaryDir workspace;
    QDir root(workspace.path());
    const auto parent = root.filePath(QStringLiteral("indexed"));
    const auto oldMount = parent + QStringLiteral("/mount-a");
    const auto newMount = root.filePath(QStringLiteral("mount-b"));
    const auto indexFolder = oldMount + QStringLiteral("/Sounds");
    const auto original = indexFolder + QStringLiteral("/Metal.wav");
    const auto relocated = newMount + QStringLiteral("/Sounds/Metal.wav");
    const auto profile = root.filePath(QStringLiteral("profile"));
    const auto database = profile + QStringLiteral("/index.sqlite");
    const auto identity = QStringLiteral("linux:fixture-a");
    const auto replacement = QStringLiteral("linux:fixture-b");
    const auto audio = QByteArray::fromHex("524946462800000057415645666d7420100000000100010080bb00000077010002001000"
                                          "646174610400000000000000");
    const auto write = [&audio](const QString &path, int rate) {
        auto bytes = audio;
        qToLittleEndian<quint32>(rate, bytes.data() + 24);
        qToLittleEndian<quint32>(2 * rate, bytes.data() + 28);
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
    };
    const auto update = [&](const LibraryVolumes &mounted, bool changed = false,
                            const QString &cachePath = {}, const Preferences &preferences = {}) {
        QPromise<IndexState> promise;
        promise.start();
        int reads = 0;
        updateLibraryIndex(promise, cachePath.isEmpty() ? database : cachePath, {parent, indexFolder},
            preferences, QStringLiteral("en"), {}, {},
            [&] { return changed && reads++ > 0 ? LibraryVolumes{} : mounted; });
        promise.finish();
        const auto result = promise.future().result();
        if (!result.error.isEmpty())
            qCritical().noquote() << result.error;
        return result;
    };
    const auto search = [&](QStringView text) {
        QString error;
        const auto query = Query::parse(text, error);
        QPromise<IndexResult> promise;
        promise.start();
        searchLibraryIndex(promise, database, *query, 10, 0);
        promise.finish();
        return promise.future().result();
    };
    const LibraryVolumes firstVolumes{{identity, oldMount, QStringLiteral("/")}};
    if (!workspace.isValid() || !root.mkpath(indexFolder) || !write(original, 48000))
        return false;
    const auto initial = update(firstVolumes);
    if (initial.files != 1 || initial.volumeLocations.value(indexFolder) != VolumeLocation{identity, QStringLiteral("Sounds")})
        return false;
    auto result = search(u"");
    if (result.files.size() != 1 || result.files.first().offline || result.metadata.first().sampleRate != 48000
        || result.total != 1)
        return false;

    if (!root.rename(oldMount, newMount) || !root.mkpath(indexFolder) || !write(original, 96000))
        return false;
    const LibraryVolumes otherVolumes{{replacement, oldMount, QStringLiteral("/")},
                                    {QString{}, newMount, QStringLiteral("/")}};
    auto offline = update(otherVolumes);
    Preferences saved;
    saved.indexVolumeLocations = initial.volumeLocations;
    const auto rebuilt = update(otherVolumes, false, profile + QStringLiteral("/new-index.sqlite"), saved);
    if (rebuilt.files != 0 || rebuilt.offlineRoots != QStringList{indexFolder})
        return false;
    result = search(u"metal hz:48000");
    if (offline.offlineRoots != QStringList{indexFolder} || result.files.size() != 1 || !result.files.first().offline
        || !search(u"hz:96000").files.isEmpty() || result.files.first().path != original)
        return false;
    const auto cached = result.metadata.first().cachedFields;
    if (!std::any_of(cached.cbegin(), cached.cend(), [](const MetadataField &field) {
        return field.key == u"hz" && field.value.toInt() == 48000;
    }))
        return false;
    QPromise<MetadataExport> copy;
    copy.start();
    exportMetadata(copy, result.files, MetadataFormat::Tsv, MetadataScope::VisibleColumns,
        {QStringLiteral("hz")}, false, {}, QStringLiteral("en"), {}, {cached});
    copy.finish();
    if (copy.future().result().text != u"48000")
        return false;

    const LibraryVolumes movedVolumes{{replacement, oldMount, QStringLiteral("/")},
                                      {identity, newMount, QStringLiteral("/")}};
    if (!update(movedVolumes, true).volumesChanged || !search(u"metal").files.value(0).offline)
        return false;
    const auto reconnected = update(movedVolumes);
    result = search(u"metal hz:48000");
    return reconnected.offlineRoots.isEmpty() && reconnected.files == 1 && update(movedVolumes).files == 1
        && search(u"hz:96000").files.isEmpty() && result.files.size() == 1
        && result.files.first().path == relocated && !result.files.first().offline
        && reconnected.watchedPaths.contains(newMount + QStringLiteral("/Sounds"));
}

bool exerciseAcousticIndex()
{
    using namespace somium;
    const QTemporaryDir workspace;
    const QDir folder(workspace.path());
    if (!workspace.isValid() || !folder.mkdir(QStringLiteral("media")))
        return false;
    const auto write = [&folder](QString name, int frequency, double level) {
        constexpr int frames = 24'000;
        auto content = QByteArray::fromHex("524946460000000057415645666d7420100000000100010080bb00000077010002001000"
                                          "6461746100000000");
        content.resize(44 + frames * 2);
        qToLittleEndian<quint32>(content.size() - 8, content.data() + 4);
        qToLittleEndian<quint32>(frames * 2, content.data() + 40);
        for (int frame = 0; frame < frames; ++frame) {
            const auto sample = level * std::sin(2.0 * std::numbers::pi * frame * frequency / 48000);
            qToLittleEndian<qint16>(qint16(std::lround(sample * 32767)), content.data() + 44 + frame * 2);
        }
        const auto path = folder.filePath(QStringLiteral("media/") + name);
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(content) == content.size() ? path : QString{};
    };
    const auto reference = write(QStringLiteral("001.wav"), 200, 0.1);
    const auto similar = write(QStringLiteral("002.wav"), 250, 0.09);
    const auto bright = write(QStringLiteral("003.wav"), 4000, 0.003);
    if (reference.isEmpty() || similar.isEmpty() || bright.isEmpty())
        return false;
    const auto database = folder.filePath(QStringLiteral("cache/library.sqlite"));
    const auto runIndex = [&](bool acoustics) {
        QPromise<IndexState> promise;
        promise.start();
        Preferences preferences;
        preferences.indexAcoustics = acoustics;
        updateLibraryIndex(promise, database, {folder.filePath(QStringLiteral("media"))}, preferences, QStringLiteral("en"));
        promise.finish();
        return promise.future().result();
    };
    const auto find = [&](QStringView expression, const QString &target = {}) {
        QString error;
        const auto query = Query::parse(expression, error);
        if (!query)
            return IndexResult{error, {}, {}, false};
        QPromise<IndexResult> promise;
        promise.start();
        searchLibraryIndex(promise, database, *query, 20, 0, target);
        promise.finish();
        return promise.future().result();
    };
    if (!runIndex(false).error.isEmpty() || !find({}, reference).files.isEmpty()
        || !runIndex(true).error.isEmpty())
        return false;
    const auto hits = find({}, reference);
    if (!hits.error.isEmpty() || hits.files.size() != 2 || hits.files.at(0).path != similar || hits.files.at(1).path != bright) {
        qCritical().noquote() << "Unexpected acoustic ranking" << hits.files.size() << hits.error;
        return false;
    }
    const auto keywords = find(u"tag:bright tag:quiet tag:loopable");
    if (keywords.files.size() != 1 || keywords.files.constFirst().path != bright) {
        qCritical().noquote() << "Unexpected acoustic keyword result"
            << (hits.metadata.size() == 2 ? hits.metadata.at(1).inferredTags : QStringList{});
        return false;
    }
    const auto narrowed = find(u"-tag:bright", reference);
    if (narrowed.files.size() != 1 || narrowed.files.constFirst().path != similar)
        return false;
    const auto external = folder.filePath(QStringLiteral("elsewhere.wav"));
    if (!QFile::copy(reference, external) || find({}, external).files.size() != 3)
        return false;
    return runIndex(false).error.isEmpty() && find({}, reference).files.isEmpty() && find(u"tag:bright").files.isEmpty();
}

bool benchmarkIndex()
{
    using namespace somium;
    const QTemporaryDir workspace;
    const auto path = QDir(workspace.path()).filePath(QStringLiteral("large-library.sqlite"));
    QPromise<IndexState> initialize;
    initialize.start();
    updateLibraryIndex(initialize, path, {}, {}, QStringLiteral("en"));
    initialize.finish();
    if (!workspace.isValid() || !initialize.future().result().error.isEmpty())
        return false;

    const auto connection = QStringLiteral("fixture");
    bool seeded = false;
    {
        auto database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        database.setDatabaseName(path);
        if (database.open()) {
            QSqlQuery query(database);
            seeded = query.exec(QStringLiteral(
                "WITH RECURSIVE seq(value) AS (SELECT 1 UNION ALL SELECT value+1 FROM seq WHERE value < 500000)"
                " INSERT INTO documents(path, size, modified, encoding, tags, rate, bits, channels, duration, searchable)"
                " SELECT '/sounds/pack_' || (value/100) || '/fixture_' || value || '.wav',"
                " 10000, 1, 'synthetic',"
                " CASE WHEN value%500=0 THEN '{\"desc\":[\"metal rattle\"],\"tags\":[\"metal rattle\"]}' ELSE '{}' END,"
                " 96000, 24, 2, 1600,"
                " CASE WHEN value%500=0 THEN 'fixture_' || value || '.wav metal rattle'"
                " ELSE 'fixture_' || value || '.wav' END FROM seq"));
            if (!seeded)
                qCritical().noquote() << query.lastError().text();
        }
    }
    QSqlDatabase::removeDatabase(connection);
    if (!seeded)
        return false;

    QString error;
    const auto query = Query::parse(u"desc:\"metal rattle\" hz:>=96000 ch:2 dur:<10s -music", error);
    if (!query)
        return false;
    for (int sample = 0; sample < 5; ++sample) {
        QElapsedTimer timer;
        timer.start();
        QPromise<IndexResult> promise;
        promise.start();
        searchLibraryIndex(promise, path, *query, 500, 0);
        promise.finish();
        const auto result = promise.future().takeResult();
        qInfo("500,000-file indexed search returned %lld hits in %.2f ms",
              static_cast<long long>(result.files.size()), timer.nsecsElapsed() / 1e6);
        // The page stops at 500 rows, but the readout has to name the whole
        // matching set: 1000 rows carry the description qualifier.
        if (!result.error.isEmpty() || result.files.size() != 500 || !result.hasMore || result.total != 1000)
            return false;
    }
    return true;
}

// The field list the window offers is only honest while it matches the list
// the parser accepts and every example in it actually parses. Both halves had
// drifted apart before the catalogue existed, so the test checks both.
bool exerciseFieldCatalogue()
{
    using namespace somium;
    QStringList documented;
    for (const auto &field : searchFields()) {
        if (!field.prefix.endsWith(u':') || field.example.isEmpty() || field.summary.isEmpty()) {
            qCritical("Search field %s is incomplete.", qUtf8Printable(field.prefix));
            return false;
        }
        documented.append(field.prefix.chopped(1));
        QString error;
        if (!Query::parse(field.example, error) || !error.isEmpty()) {
            qCritical("Search field %s quotes an example that does not parse: %s", qUtf8Printable(field.prefix),
                      qUtf8Printable(error));
            return false;
        }
    }
    documented.sort();
    auto accepted = Query::fieldNames();
    accepted.sort();
    if (documented != accepted) {
        qCritical() << "Documented fields" << documented << "do not match the parser's" << accepted;
        return false;
    }
    for (const auto &entry : searchOperators()) {
        QString error;
        if (!Query::parse(entry.syntax, error) || !error.isEmpty()) {
            qCritical("Search operator sample %s does not parse: %s", qUtf8Printable(entry.syntax),
                      qUtf8Printable(error));
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication application(argc, argv);
    if (!exerciseSyntax() || !exercisePinyin() || !exerciseFieldCatalogue() || !exerciseInspectorSearch()
        || !exercisePresentation() || !exerciseVolume() || !exerciseVolumeLocations() || !exerciseIndex()
        || !exerciseAcousticIndex()) {
        qCritical("Folder query or presentation verification failed.");
        return 1;
    }
    if (!exerciseRemountedIndex()) {
        qCritical("Volume remount or offline metadata verification failed.");
        return 1;
    }
    if (!exerciseFolderCache()) {
        qCritical("Folder scan pause or persistent cache verification failed.");
        return 1;
    }
    if (application.arguments().contains(QStringLiteral("--benchmark-index")) && !benchmarkIndex()) {
        qCritical("Synthetic index benchmark failed.");
        return 1;
    }
    return 0;
}
