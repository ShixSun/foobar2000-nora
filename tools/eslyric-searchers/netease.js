export function getConfig(cfg) {
    cfg.name = "网易云音乐";
    cfg.version = "2.1";
    cfg.author = "Shix";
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

function mergeBilingual(mainLrc, transLrc) {
    if (!transLrc || !/\[\d{2}:\d{2}/.test(mainLrc) || !/\[\d{2}:\d{2}/.test(transLrc)) {
        return mainLrc;
    }
    if (!hasSubstantiveLyrics(transLrc)) {
        return mainLrc;
    }
    const kept = [];
    const lines = String(transLrc).replace(/^\uFEFF/, "").split(/\r?\n|\r/);
    for (let i = 0; i < lines.length; i++) {
        const line = lines[i].trim();
        if (!/^\[\d{2}:\d{2}/.test(line)) continue;
        const body = line.replace(/\[[^\]]*\]/g, "").trim();
        if (body && body !== "//") kept.push(line);
    }
    if (!kept.length) return mainLrc;
    return mainLrc.replace(/\s+$/, "") + "\n" + kept.join("\n");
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
    if (artist) queries.push(title + " " + artist);
    queries.push(title);

    const headers = {
        "Referer": "https://music.163.com/",
        "Cookie": "os=pc; appver=2.9.7",
        "Accept": "application/json",
        "User-Agent": "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36"
    };

    const seen = {};
    const songs = [];
    let hostFailed = false;
    const collectSongs = (list) => {
        if (!Array.isArray(list)) return;
        for (let i = 0; i < list.length; i++) {
            const s = list[i];
            if (!s || !s.id || seen[s.id]) continue;
            const tScore = titleScore(s.name || "", rawTitle, title, wantDerivative);
            if (tScore < 0) continue;
            seen[s.id] = true;
            const arList = Array.isArray(s.ar) ? s.ar : (Array.isArray(s.artists) ? s.artists : []);
            const singers = arList.map(a => a && a.name ? a.name : "").filter(Boolean).join(" / ");
            const album = (s.al && s.al.name) || (s.album && s.album.name) || "";
            const dur = (s.dt || s.duration || 0) / 1000.0;
            let rank = tScore;
            if (artist && artistMatches(singers, artist)) rank += 40;
            if (!wantDerivative && isDerivativeTitle(s.name)) rank -= 45;
            if (meta.duration > 10 && dur > 10) {
                const diff = Math.abs(meta.duration - dur);
                if (diff <= 3) rank += 25;
                else if (diff <= 8) rank += 12;
                else if (diff > 30) rank -= 25;
            }
            songs.push({ id: s.id, title: s.name || "", artist: singers, album: album, rank: rank });
        }
    };

    for (let q = 0; q < queries.length && songs.length < 8 && !hostFailed; q++) {
        const before = songs.length;
        const primaryUrl = "https://music.163.com/api/cloudsearch/pc?s=" + encodeURIComponent(queries[q]) + "&type=1&limit=10";
        request({ method: "GET", url: primaryUrl, headers: headers, timeout: 6000 }, (err, res, body) => {
            if (err || !res || res.statusCode === 429 || res.statusCode >= 500) { hostFailed = true; return; }
            if (res.statusCode !== 200 || !body) return;
            try {
                const obj = JSON.parse(body);
                if (obj && (obj.code === 406 || obj.code === -460)) { hostFailed = true; return; }
                collectSongs(obj && obj.result && obj.result.songs);
            } catch (e) {}
        });
        if (!hostFailed && songs.length === before) {
            const fallbackUrl = "https://music.163.com/api/search/get/web?s=" + encodeURIComponent(queries[q]) + "&type=1&limit=10";
            request({ method: "GET", url: fallbackUrl, headers: headers, timeout: 6000 }, (err, res, body) => {
                if (err || !res || res.statusCode === 429 || res.statusCode >= 500) { hostFailed = true; return; }
                if (res.statusCode !== 200 || !body) return;
                try {
                    const obj = JSON.parse(body);
                    if (obj && (obj.code === 406 || obj.code === -460)) { hostFailed = true; return; }
                    collectSongs(obj && obj.result && obj.result.songs);
                } catch (e) {}
            });
        }
        if (songs.length >= 4) break;
    }
    if (hostFailed && !songs.length) return;

    songs.sort((a, b) => b.rank - a.rank);
    const limit = Math.min(songs.length, 6);
    for (let i = 0; i < limit && !hostFailed; i++) {
        const s = songs[i];
        const lrcUrl = "https://music.163.com/api/song/lyric?id=" + encodeURIComponent(String(s.id)) + "&lv=1&tv=1";
        request({ method: "GET", url: lrcUrl, headers: headers, timeout: 6000 }, (err, res, body) => {
            if (err || !res || res.statusCode === 429 || res.statusCode >= 500) { hostFailed = true; return; }
            if (res.statusCode !== 200 || !body) return;
            try {
                const obj = JSON.parse(body);
                if (obj && (obj.code === 406 || obj.code === -460)) { hostFailed = true; return; }
                const mainLrc = (obj && obj.lrc && obj.lrc.lyric) || "";
                if (!hasSubstantiveLyrics(mainLrc)) return;
                const transLrc = (obj && obj.tlyric && obj.tlyric.lyric) || "";
                const item = man.createLyric();
                item.title = s.title;
                item.artist = s.artist;
                item.album = s.album;
                item.lyricText = mergeBilingual(mainLrc, transLrc);
                item.location = lrcUrl;
                man.addLyric(item);
            } catch (e) {}
        });
    }
}
