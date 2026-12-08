// Connection to the Horizore update server (Supabase), the same project the Mac app uses.
//
// Only the public (publishable / anon) key belongs here. It can only read published rows, because of the
// row level security policy in releases_windows.sql. The service_role key must never be put in this file
// or in the repo: publish-release.sh reads it from $SUPABASE_SERVICE_KEY.
#pragma once

namespace UpdateConfig {

inline constexpr const char* kSupabaseUrl = "https://aybcyfywjmxyydefturv.supabase.co";
inline constexpr const char* kAnonKey = "sb_publishable_ijdpDFeiUpkejJ77UphCjg_ir9sIPsF";

// Windows installers are listed in their own table, so a PC is never offered a Mac installer.
// Columns: version, notes (one commit per line), download_url, min_os, published, published_at.
inline constexpr const char* kReleasesTable = "releases_windows";

// GET {kSupabaseUrl}/rest/v1/releases_windows?published=eq.true&order=published_at.desc&limit=1
//   with headers  apikey: kAnonKey   and, only if the key starts with "eyJ",  Authorization: Bearer kAnonKey
inline constexpr const char* kRestPath = "/rest/v1/releases_windows";

// Realtime (WebSocket): wss://aybcyfywjmxyydefturv.supabase.co/realtime/v1/websocket?apikey=kAnonKey&vsn=1.0.0
inline constexpr const char* kRealtimePath = "/realtime/v1/websocket";

// How often to check as a fallback when Realtime is not connected, in minutes
inline constexpr int kFallbackCheckMinutes = 30;

}  // namespace UpdateConfig
