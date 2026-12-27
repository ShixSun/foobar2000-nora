export function getConfig(cfg) {
    cfg.name = "LRCLIB";
    cfg.version = "2.1";
    cfg.author = "Nora";
    cfg.useRawMeta = false;
}

const NOISE_TAG_RE = "(?:remaster(?:ed|ing)?|live|feat\\.?|ft\\.?|version|ver\\.?|edit(?:ed)?|mix|remix(?:ed)?|acoustic|instrumental|off\\s*vocal|tv\\s*size|deluxe|bonus|explicit|mono|stereo|demo|single|radio|ost|伴奏|纯音乐|现场|版|重制|精选|试听|合唱|主题曲|插曲|片尾曲|片头曲|完整版|国语版|电视剧|电影|综艺|原声)";

function cleanKeyword(text, keepDerivative) {
    let raw = String(text || "").trim().replace(/^\d{1,3}[\.\-\s、]+\s*(?=\S)/, "");
    if (!raw) return "";
    if (keepDerivative) return raw.replace(/\s+/g, " ");
    const cleaned = raw
        .replace(new RegExp("[\\(\\[\\{（【][^\\)\\]\\}）】]*\\b" + NOISE_TAG_RE + "\\b[^\\)\\]\\}）】]*[\\)\\]\\}）】]", "gi"), " ")
        .replace(/[\(\[\{（【][^)\]\}）】]*(?:伴奏|纯音乐|现场|重制|主题曲|插曲|片尾曲|片头曲|完整版|国语版|电视剧|电影|综艺|原声)[^)\]\}）】]*[\)\]\}）】]/gi, " ")
        .replace(new RegExp("\\s+[-–—]\\s+.*" + NOISE_TAG_RE + ".*$", "gi"), " ")
        .replace(/\s+(?:feat\.?|ft\.?)\s+.+$/gi, " ")
        .replace(/\s+/g, " ")
        .trim();
    return cleaned || raw;
}

function normKey(text) {
    return String(text || "")
        .toLowerCase()
        .replace(/[\s\-–—_.,!?;:'"“”‘’()\[\]{}（）【】\u00b7/\\&+]+/g, "");
}

function titleScore(candTitle, targetTitle, cleanTarget, wantDerivative) {
    const rawC = String(candTitle || "").trim();
    if (!rawC) return -1000;
    const nc = normKey(rawC);
    const nt = normKey(targetTitle);
    const ncl = normKey(cleanTarget);
    const cc = normKey(cleanKeyword(rawC, wantDerivative));
    if (!nc || (!nt && !ncl)) return -1000;
    if (nc === nt || (ncl && nc === ncl) || (cc && ncl && cc === ncl)) return 100;
    const baseT = ncl || nt;
    const baseC = cc || nc;
    const minLen = Math.min(baseC.length, baseT.length);
    if (minLen >= 2 && (baseC.indexOf(baseT) >= 0 || baseT.indexOf(baseC) >= 0)) {
        const ratio = minLen / Math.max(baseC.length, baseT.length);
        if (ratio >= 0.45) return 55;
    }
    return -1000;
}

function hasSubstantiveLyrics(text) {
    if (!text) return false;
    const trimmed = String(text).replace(/^\uFEFF/, "").trim();
    if (!trimmed) return false;
    if (trimmed.indexOf("纯音乐，请欣赏") >= 0 || trimmed.indexOf("纯音乐,请欣赏") >= 0) return false;
    const lines = trimmed.split(/\r?\n|\r/);
    let body = 0;
    for (let i = 0; i < lines.length; i++) {
        const plain = lines[i].replace(/\[[^\]]*\]/g, "").trim();
        if (plain.length > 0 && plain !== "//" && ++body >= 2) return true;
    }
    return false;
}

function isDerivativeTitle(title) {
    return /\b(?:live|dj|remix|cover|ktv|karaoke|instrumental|off\s*vocal)\b|现场|伴奏|纯音乐|翻唱|翻自|串烧|合集|变速|加速|降调/i.test(title || "");
}

function primaryArtist(raw) {
    return String(raw || "").split(/[\/;、×，,&]|\b(?:feat\.?|ft\.?)\b/i)[0].trim();
}

function artistMatches(candidate, target) {
    const a = String(candidate || "").toLowerCase().replace(/\s+/g, "");
    const b = String(target || "").toLowerCase().replace(/\s+/g, "");
    if (!a || !b) return false;
    if (a === b) return true;
    return Math.min(a.length, b.length) >= 2 && (a.indexOf(b) >= 0 || b.indexOf(a) >= 0);
}

export function getLyrics(meta, man) {
    const rawTitle = String(meta.title || "").trim();
    const wantDerivative = isDerivativeTitle(rawTitle);
    const title = cleanKeyword(rawTitle, wantDerivative);
    const artist = primaryArtist(meta.artist);
    if (!title) return;

    const queries = [];
    if (artist) {
        queries.push("https://lrclib.net/api/search?track_name=" + encodeURIComponent(title) + "&artist_name=" + encodeURIComponent(artist));
        queries.push("https://lrclib.net/api/search?q=" + encodeURIComponent(title + " " + artist));
    }
    queries.push("https://lrclib.net/api/search?q=" + encodeURIComponent(title));

    const seen = {};
    const items = [];
    const headers = {
        "User-Agent": "NoraAudio/0.2 (https://github.com/ShixSun/foobar2000-nora)"
    };

    let hostFailed = false;
    for (let q = 0; q < queries.length && items.length < 8 && !hostFailed; q++) {
        request({ method: "GET", url: queries[q], headers: headers, timeout: 6000 }, (err, res, body) => {
            if (err || !res || res.statusCode === 429 || res.statusCode >= 500) { hostFailed = true; return; }
            if (res.statusCode !== 200 || !body) return;
            try {
                const list = JSON.parse(body);
                if (!Array.isArray(list)) return;
                for (let i = 0; i < list.length && items.length < 10; i++) {
                    const row = list[i];
                    if (!row || !row.id || seen[row.id] || row.instrumental) continue;
                    const tScore = titleScore(row.trackName || "", rawTitle, title, wantDerivative);
                    if (tScore < 0) continue;
                    const rawSynced = (row.syncedLyrics || "").replace(/^\uFEFF/, "").trim();
                    const rawPlain = (row.plainLyrics || "").replace(/^\uFEFF/, "").trim();
                    const synced = rawSynced && /\[\d{2}:\d{2}/.test(rawSynced) && hasSubstantiveLyrics(rawSynced) ? rawSynced : "";
                    const plain = !synced && rawPlain && hasSubstantiveLyrics(rawPlain) ? rawPlain : "";
                    const text = synced || plain;
                    if (!text) continue;
                    seen[row.id] = true;
                    let rank = tScore + (synced ? 30 : 0);
                    if (artist && artistMatches(row.artistName || "", artist)) rank += 40;
                    if (!wantDerivative && isDerivativeTitle(row.trackName || "")) rank -= 45;
                    if (meta.duration > 10 && row.duration > 10) {
                        const diff = Math.abs(meta.duration - row.duration);
                        if (diff <= 3) rank += 25;
                        else if (diff <= 8) rank += 12;
                        else if (diff > 30) rank -= 25;
                    }
                    items.push({
                        title: row.trackName || title,
                        artist: row.artistName || artist,
                        album: row.albumName || "",
                        text: text,
                        rank: rank,
                        url: queries[q]
                    });
                }
            } catch (e) {}
        });
        if (items.length >= 4) break;
    }

    items.sort((a, b) => b.rank - a.rank);
    const limit = Math.min(items.length, 6);
    for (let i = 0; i < limit; i++) {
        const it = items[i];
        const lyric = man.createLyric();
        lyric.title = it.title;
        lyric.artist = it.artist;
        lyric.album = it.album;
        lyric.lyricText = it.text;
        lyric.location = it.url;
        man.addLyric(lyric);
    }
}
