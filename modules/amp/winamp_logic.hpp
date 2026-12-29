#pragma once
// Amp logic: turn a Winamp window title into a song name and expand format strings.
// Header-only and platform independent so it can be unit tested.
#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>
#include <string>
#include <cstdlib>
#include <cwchar>
#include <string_view>

namespace amp {

inline constexpr const char* kDefaultTag = "[#SM] Now Playing \"<i>%songlink</i>\"";
inline constexpr const char* kDefaultBroadcast = ":plays <i>%songlink</i> #SM";
inline constexpr unsigned kPollMs = 3000;

/// "3. Artist - Title.mp3 - Winamp" -> "Artist - Title"
inline std::wstring clean_title(std::wstring song) {
  if (auto pos = song.rfind(L" - Winamp"); pos != std::wstring::npos) song.resize(pos);
  if (auto pos = song.rfind(L".mp3"); pos != std::wstring::npos) song.resize(pos);
  std::size_t d = 0;
  while (d < song.size() && song[d] >= L'0' && song[d] <= L'9') ++d;
  if (d > 0 && song.compare(d, 2, L". ") == 0) song.erase(0, d + 2);
  return song;
}

/// Escapes characters that would be read as markup when the song lands in a description or speech.
inline std::wstring escape_markup(const std::wstring& s) {
  std::wstring o;
  for (const wchar_t c : s) {
    if (c == L'&') o += L"&amp;";
    else if (c == L'<') o += L"&lt;";
    else if (c == L'>') o += L"&gt;";
    else o += c;
  }
  return o;
}

/// Expands %song, %link (the track's web link, empty when the source doesn't have one - plain Winamp or a generic
/// media session never does; only the Spotify Connect API extension can) and %songlink (the song title itself as
/// a clickable link to %link - what most people actually want shown, since a raw URL printed next to the title is
/// ugly; falls back to plain %song text when no link is known, so it degrades gracefully for non-Spotify sources),
/// and converts to Latin-1 (the protocol's character set); other characters become '?'.
inline std::string replace_tags(std::string_view fmt, const std::wstring& song, const std::wstring& link = L"") {
  const std::wstring safe = escape_markup(song);
  std::string out;
  auto push = [&](wchar_t c) { out.push_back(c < 256 ? static_cast<char>(static_cast<unsigned char>(c)) : '?'); };
  auto push_wstr = [&](const std::wstring& s) { for (const wchar_t c : s) push(c); };
  for (std::size_t i = 0; i < fmt.size(); ++i) {
    if (fmt[i] == '%' && fmt.compare(i, 9, "%songlink") == 0) {
      if (link.empty()) {
        push_wstr(safe);
      } else {
        push_wstr(L"<a href=\"");
        push_wstr(link);  // a URL is already plain ASCII, so no markup-escaping needed
        push_wstr(L"\">");
        push_wstr(safe);
        push_wstr(L"</a>");
      }
      i += 8;
    } else if (fmt[i] == '%' && fmt.compare(i, 5, "%song") == 0) {
      push_wstr(safe);
      i += 4;
    } else if (fmt[i] == '%' && fmt.compare(i, 5, "%link") == 0) {
      push_wstr(link);  // a URL is already plain ASCII, so no markup-escaping needed
      i += 4;
    } else {
      push(static_cast<wchar_t>(static_cast<unsigned char>(fmt[i])));
    }
  }
  return out;
}

/// ":text" -> emote line; anything else is spoken.
inline std::string broadcast_line(std::string_view fmt, const std::wstring& song, const std::wstring& link = L"") {
  if (fmt.empty() || song.empty()) return {};
  if (fmt[0] == ':') return ":" + replace_tags(fmt.substr(1), song, link);
  return "\"" + replace_tags(fmt, song, link);
}

/// The text before and after %song/%link/%songlink in a tag format (what a stale copy of the tag looks like). Latin-1.
inline std::pair<std::string, std::string> split_format(std::string_view fmt) {
  std::size_t first = std::string_view::npos, last_end = 0;
  for (const std::string_view key : {"%song", "%link", "%songlink"}) {
    const auto a = fmt.find(key);
    if (a == std::string_view::npos) continue;
    first = std::min(first, a);
    last_end = std::max(last_end, fmt.rfind(key) + key.size());
  }
  if (first == std::string_view::npos) return {replace_tags(fmt, L""), {}};
  return {replace_tags(fmt.substr(0, first), L""), replace_tags(fmt.substr(last_end), L"")};
}

// ---- Windows media sessions (what the OBS Spotify plugin reads, via the system media controls) --------------
enum class Source { Winamp, Spotify, AnyMedia, Spicetify };

struct Session {
  std::wstring app, artist, title;
  int status = 0;  ///< 4 = playing
  std::wstring art;  ///< path of the album-art picture the reader saved ('' = none)
  std::wstring url;  ///< the track's open.spotify.com link ('' = not known - only the Connect API extension has it)
};

inline std::wstring lower(std::wstring s) {
  for (auto& c : s) if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c + 32);
  return s;
}

/// One snapshot line: "S<TAB>app<TAB>status<TAB>artist<TAB>title".
inline bool parse_session(const std::wstring& line, Session& out) {
  std::vector<std::wstring> f;
  std::size_t from = 0;
  for (;;) {
    const auto t = line.find(L'\t', from);
    f.push_back(line.substr(from, t == std::wstring::npos ? std::wstring::npos : t - from));
    if (t == std::wstring::npos) break;
    from = t + 1;
  }
  if (f.size() < 5 || f[0] != L"S") return false;
  out.app = f[1];
  out.status = static_cast<int>(std::wcstol(f[2].c_str(), nullptr, 10));
  out.artist = f[3];
  out.title = f[4];
  out.art = f.size() > 5 ? f[5] : std::wstring();
  return true;
}

inline bool looks_like_firefox(const std::wstring& app) {
  const auto a = lower(app);
  if (a.find(L"firefox") != std::wstring::npos) return true;
  return a.size() == 16 && std::all_of(a.begin(), a.end(), [](wchar_t c) { return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'); });
}

/// The session that should count as "now playing" for the chosen source (title empty = none).
inline Session pick_session(const std::vector<Session>& sessions, Source source) {
  const Session* best = nullptr;
  int best_rank = 0;
  for (const auto& s : sessions) {
    if (s.status != 4 || s.title.empty()) continue;
    const bool spotify_app = lower(s.app).find(L"spotify") != std::wstring::npos;
    int rank = 0;
    if (spotify_app) rank = 3;
    else if (looks_like_firefox(s.app)) rank = source == Source::Spotify || source == Source::AnyMedia || source == Source::Spicetify ? 2 : 0;
    else if (source == Source::AnyMedia) rank = 1;
    if (rank > best_rank) { best_rank = rank; best = &s; }
  }
  return best ? *best : Session{};
}

/// "Artist - Title" for a session (just the title when there is no artist); empty if nothing is playing.
inline std::wstring song_text(const Session& s) {
  if (s.title.empty()) return {};
  return s.artist.empty() ? s.title : s.artist + L" - " + s.title;
}

inline std::wstring pick_song(const std::vector<Session>& sessions, Source source) { return song_text(pick_session(sessions, source)); }

}  // namespace amp
