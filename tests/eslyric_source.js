// Installed only in the isolated host-check profile. Never shipped.
export function getConfig(config) {
    config.name = 'Amber integration fixture';
    config.version = '1.0';
    config.author = 'Amber tests';
}

export function getLyrics(meta, manager) {
    const lyric = manager.createLyric();
    lyric.title = meta.title;
    lyric.artist = meta.artist;
    lyric.album = 'Provider edition';
    lyric.lyricText = '[00:00.00]ESLyric search selection verified\n[00:05.00]Selected provider lyric displayed\n';
    manager.addLyric(lyric);
}
