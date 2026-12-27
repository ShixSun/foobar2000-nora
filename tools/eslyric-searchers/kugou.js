export function getConfig(cfg) {
    cfg.name = "酷狗音乐";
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

function utf8BytesToString(bytes) {
    let out = "";
    for (let i = 0; i < bytes.length;) {
        const b0 = bytes[i++];
        if (b0 < 0x80) {
            out += String.fromCharCode(b0);
        } else if ((b0 & 0xe0) === 0xc0 && i < bytes.length) {
            out += String.fromCharCode(((b0 & 0x1f) << 6) | (bytes[i++] & 0x3f));
        } else if ((b0 & 0xf0) === 0xe0 && i + 1 < bytes.length) {
            out += String.fromCharCode(((b0 & 0x0f) << 12) | ((bytes[i++] & 0x3f) << 6) | (bytes[i++] & 0x3f));
        } else if ((b0 & 0xf8) === 0xf0 && i + 2 < bytes.length) {
            const cp = ((b0 & 0x07) << 18) | ((bytes[i++] & 0x3f) << 12) | ((bytes[i++] & 0x3f) << 6) | (bytes[i++] & 0x3f);
            if (cp <= 0x10ffff && !(cp >= 0xd800 && cp <= 0xdfff)) {
                out += String.fromCodePoint(cp);
            }
        }
    }
    return out.replace(/^\uFEFF/, "");
}

function base64ToArrayBuffer(str) {
    const clean = String(str || "").replace(/[^A-Za-z0-9+/=]/g, "");
    const chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const table = new Uint8Array(256);
    for (let i = 0; i < chars.length; ++i) {
        table[chars.charCodeAt(i)] = i;
    }
    let pad = 0;
    if (clean.endsWith("==")) pad = 2;
    else if (clean.endsWith("=")) pad = 1;
    const outLen = Math.max(0, Math.floor((clean.length * 3) / 4) - pad);
    const arrBuf = new ArrayBuffer(outLen);
    const bytes = new Uint8Array(arrBuf);
    let cursor = 0;
    for (let i = 0; i < clean.length; i += 4) {
        const c1 = table[clean.charCodeAt(i)];
        const c2 = table[clean.charCodeAt(i + 1)];
        const c3 = table[clean.charCodeAt(i + 2)];
        const c4 = table[clean.charCodeAt(i + 3)];
        if (cursor < outLen) bytes[cursor++] = (c1 << 2) | (c2 >> 4);
        if (cursor < outLen) bytes[cursor++] = ((c2 & 15) << 4) | (c3 >> 2);
        if (cursor < outLen) bytes[cursor++] = ((c3 & 3) << 6) | (c4 & 63);
    }
    return arrBuf;
}

export function getLyrics(meta, man) {
    const rawTitle = String(meta.title || "").trim();
    const wantDerivative = isDerivativeTitle(rawTitle);
    const title = cleanKeyword(rawTitle, wantDerivative);
    const artist = primaryArtist(meta.artist);
    if (!title) return;

    const durMs = meta.duration > 5 ? Math.round(meta.duration * 1000) : 0;
    const urls = [];
    if (artist) {
        let u = "https://lyrics.kugou.com/search?ver=1&man=yes&client=pc&keyword=" + encodeURIComponent(artist + "-" + title);
        if (durMs > 0) u += "&duration=" + durMs;
        u += "&hash=";
        urls.push(u);
    }
    urls.push("https://lyrics.kugou.com/search?ver=1&man=yes&client=pc&keyword=" + encodeURIComponent(title) + "&hash=");

    const seen = {};
    const candidates = [];
    let hostFailed = false;
    for (let q = 0; q < urls.length && candidates.length < 8 && !hostFailed; q++) {
        request({ method: "GET", url: urls[q], timeout: 6000 }, (err, res, body) => {
            if (err || !res || res.statusCode === 429 || res.statusCode >= 500) { hostFailed = true; return; }
            if (res.statusCode !== 200 || !body) return;
            try {
                const obj = JSON.parse(body);
                const list = obj && obj.candidates;
                if (!Array.isArray(list)) return;
                for (let i = 0; i < list.length; i++) {
                    const item = list[i];
                    if (!item || !item.id || !item.accesskey) continue;
                    const tScore = titleScore(item.song || "", rawTitle, title, wantDerivative);
                    if (tScore < 0) continue;
                    const key = item.id + "_" + item.accesskey;
                    if (seen[key]) continue;
                    seen[key] = true;
                    const dur = (item.duration || 0) / 1000.0;
                    let rank = tScore + Math.min(20, Math.round((item.score || 0) / 3));
                    if (artist && artistMatches(item.singer || "", artist)) rank += 40;
                    if (!wantDerivative && isDerivativeTitle(item.song)) rank -= 45;
                    if (meta.duration > 10 && dur > 10) {
                        const diff = Math.abs(meta.duration - dur);
                        if (diff <= 3) rank += 25;
                        else if (diff <= 8) rank += 12;
                        else if (diff > 30) rank -= 25;
                    }
                    candidates.push({
                        id: item.id,
                        accesskey: item.accesskey,
                        title: item.song || "",
                        artist: item.singer || "",
                        rank: rank
                    });
                }
            } catch (e) {}
        });
        if (candidates.length >= 4) break;
    }
    if (hostFailed && !candidates.length) return;

    candidates.sort((a, b) => b.rank - a.rank);
    const limit = Math.min(candidates.length, 4);
    for (let i = 0; i < limit && !hostFailed; i++) {
        const c = candidates[i];
        const dlUrl = "https://lyrics.kugou.com/download?ver=1&client=pc&id=" + encodeURIComponent(c.id) + "&accesskey=" + encodeURIComponent(c.accesskey) + "&fmt=krc&charset=utf8";
        request({ method: "GET", url: dlUrl, timeout: 6000 }, (err, res, body) => {
            if (err || !res || res.statusCode === 429 || res.statusCode >= 500) { hostFailed = true; return; }
            if (res.statusCode !== 200 || !body) return;
            try {
                const obj = JSON.parse(body);
                if (!obj || !obj.content) return;
                const rawBuf = base64ToArrayBuffer(obj.content);
                if (!rawBuf || rawBuf.byteLength < 8) return;
                const bytes = new Uint8Array(rawBuf);
                const isKrc = rawBuf.byteLength >= 12 &&
                    bytes[0] === 0x6b && bytes[1] === 0x72 && bytes[2] === 0x63 && bytes[3] === 0x31;
                const item = man.createLyric();
                item.title = c.title;
                item.artist = c.artist;
                item.location = dlUrl;
                if (isKrc) {
                    item.lyricData = rawBuf;
                    item.fileType = "krc";
                } else {
                    const text = utf8BytesToString(bytes).trim();
                    if (!text || !/\[\d{2}:\d{2}/.test(text) || !hasSubstantiveLyrics(text)) return;
                    item.lyricText = text;
                }
                man.addLyric(item);
            } catch (e) {}
        });
    }
}
