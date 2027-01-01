#pragma once

// Every user file of the launcher lives in one folder on the SD card.
// `kLegacyDir` is the folder older builds used; config.txt
// is copied from it once (see migrate_legacy_data()).
#define XMB_DATA_DIR "sdmc:/switch/SwitchXMB"

namespace xmb {
inline constexpr const char* kDataDir = XMB_DATA_DIR;
inline constexpr const char* kLegacyDir = "sdmc:/switch/OpenXMB";
inline constexpr const char* kIconCacheDir = XMB_DATA_DIR "/cache/icons";
inline constexpr const char* kNroCacheDir = XMB_DATA_DIR "/cache/nro";
inline constexpr const char* kUserCacheDir = XMB_DATA_DIR "/cache/users";
inline constexpr const char* kArtCacheDir = XMB_DATA_DIR "/cache/steamgriddb";
inline constexpr const char* kTitleDir = XMB_DATA_DIR "/titles";
inline constexpr const char* kMusicDir = XMB_DATA_DIR "/music";
inline constexpr const char* kContentDir = XMB_DATA_DIR "/content";
inline constexpr const char* kThemeDir = XMB_DATA_DIR "/themes";
inline constexpr const char* kPlaylistDir = XMB_DATA_DIR "/playlists";
inline constexpr const char* kWallpaperDir = XMB_DATA_DIR "/wallpapers";
inline constexpr const char* kStartupDir = XMB_DATA_DIR "/startup";
inline constexpr const char* kThumbDir = XMB_DATA_DIR "/cache/thumbs";
inline constexpr const char* kCoverDir = XMB_DATA_DIR "/cache/covers";
inline constexpr const char* kSceneDir = XMB_DATA_DIR "/cache/scenes";
// The user's own, outside of our folder.
inline constexpr const char* kRomDir = "sdmc:/roms";
inline constexpr const char* kBoxDir = XMB_DATA_DIR "/cache/boxes";  // downloaded covers of roms, lists of libretro
inline constexpr const char* kRomPlaces = XMB_DATA_DIR "/rom_places.txt";  // other folders with games
inline constexpr const char* kRetroArchDir = "sdmc:/retroarch";
inline constexpr const char* kTicoDir = "sdmc:/tico";
}  // namespace xmb
