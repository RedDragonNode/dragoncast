using System;
using System.Collections.Generic;
using System.IO;
using System.Net;
using System.Text;

// DragonCast Stream-Info
// Sets stream title and category on Twitch, Kick and YouTube at once, and the
// description
// and visibility of a YouTube stream, with the accounts signed in to Streamer.bot. The DragonCast "Stream Info" dock in OBS
// starts this action over the WebSocket server (DoAction) and passes:
//   dcRequestId                     id that comes back with the result
//   dcMode                          empty: change title and category,
//                                   "search": look up Twitch categories,
//                                   "version": tell DragonCast which version this is
//                                   and which YouTube broadcast is known
//   dcTitle, dcCategory             title and category for every platform
//   dcTwitch, dcKick, dcYouTube     "true" for each platform to change
//   dcTitleTwitch/Kick/YouTube      own title for one platform (empty: dcTitle)
//   dcCategoryTwitch/Kick           own category for one platform (empty: dcCategory)
//   dcYouTubeCategory               YouTube category name, e.g. "Gaming" (empty: unchanged)
//   dcYouTubeDescription            YouTube description (empty: unchanged)
//   dcYouTubePrivacy                "public", "unlisted" or "private" (empty: unchanged)
//   dcYouTubeId                     YouTube broadcast to change (empty: the latest one)
//   dcCategoryIdTwitch              Twitch category id from a search (empty: by name)
//   dcQuery                         search text for "search"
// An empty title or category leaves that value unchanged.
// The result goes back to DragonCast as a WebSocket broadcast (General.Custom):
//   {"dragoncast":"streaminfo-result","requestId":"...","results":{"twitch":{...},...}}
// with "title", "category", "description" and "privacy" each "ok", "failed", "notfound", "nobroadcast" or
// "skipped", and "error" holding Streamer.bot's message when something threw.
// "search" answers {"dragoncast":"category-search","requestId":"...","results":[{"id","name","boxArt"}],"error":""}
// through Twitch's category search, with the Twitch account signed in to Streamer.bot.
// "version" answers {"dragoncast":"streaminfo-version","requestId":"...","version":3,
// "youtube":{"id","title","description","categoryId","privacy","status"}} (youtube empty: no broadcast known).
//
// Part of DragonCast (GPL v2 or later) - https://github.com/RedDragonNode/dragoncast
public class CPHInline
{
    // DragonCast asks for this and offers a new import when it is older
    const int Version = 3;

    class Outcome
    {
        public string Title = "skipped";
        public string Category = "skipped";
        public string Description = "skipped";
        public string Privacy = "skipped";
        public string Name = "";
        public string Error = "";
    }

    public bool Execute()
    {
        string requestId = Arg("dcRequestId");
        string mode = Arg("dcMode").Trim().ToLowerInvariant();
        if (mode == "version") {
            CPH.WebsocketBroadcastJson("{\"dragoncast\":\"streaminfo-version\",\"requestId\":" + Quote(requestId) +
                                       ",\"version\":" + Version + ",\"youtube\":" + Broadcast() + "}");
            return true;
        }
        if (mode == "search") {
            Search(requestId, Arg("dcQuery").Trim());
            return true;
        }

        string title = Arg("dcTitle").Trim();
        string category = Arg("dcCategory").Trim();
        var results = new List<string>();

        if (Flag("dcTwitch"))
            results.Add(Json("twitch", Twitch(Pick("dcTitleTwitch", title), Pick("dcCategoryTwitch", category),
                                              Arg("dcCategoryIdTwitch").Trim())));
        if (Flag("dcKick"))
            results.Add(Json("kick", Kick(Pick("dcTitleKick", title), Pick("dcCategoryKick", category))));
        if (Flag("dcYouTube"))
            results.Add(Json("youtube", YouTube(Pick("dcTitleYouTube", title), Arg("dcYouTubeCategory").Trim(),
                                                Arg("dcYouTubeDescription").Trim(),
                                                Arg("dcYouTubePrivacy").Trim().ToLowerInvariant(),
                                                Arg("dcYouTubeId").Trim())));

        CPH.WebsocketBroadcastJson("{\"dragoncast\":\"streaminfo-result\",\"requestId\":" + Quote(requestId) +
                                   ",\"results\":{" + string.Join(",", results) + "}}");
        return true;
    }

    Outcome Twitch(string title, string category, string categoryId)
    {
        var o = new Outcome();
        try {
            if (title.Length > 0)
                o.Title = CPH.SetChannelTitle(title) ? "ok" : "failed";
            if (category.Length > 0 && categoryId.Length > 0) {
                // Picked from the search: exactly this category
                o.Category = CPH.SetChannelGameById(categoryId) ? "ok" : "failed";
                if (o.Category == "ok")
                    o.Name = category;
            } else if (category.Length > 0) {
                var game = CPH.SetChannelGame(category);
                o.Category = game == null ? "notfound" : "ok";
                if (game != null)
                    o.Name = game.Name ?? "";
            }
        } catch (Exception e) {
            Fail(o, e, title, category);
        }
        return o;
    }

    Outcome Kick(string title, string category)
    {
        var o = new Outcome();
        try {
            if (title.Length > 0)
                o.Title = CPH.KickSetTitle(title) ? "ok" : "failed";
            if (category.Length > 0) {
                var found = CPH.KickSetCategory(category);
                o.Category = found == null ? "notfound" : "ok";
                if (found != null)
                    o.Name = found.Name ?? "";
            }
        } catch (Exception e) {
            Fail(o, e, title, category);
        }
        return o;
    }

    Outcome YouTube(string title, string category, string description, string privacy, string id)
    {
        var o = new Outcome();
        if (privacy != "public" && privacy != "unlisted" && privacy != "private")
            privacy = "";
        try {
            if (title.Length == 0 && category.Length == 0 && description.Length == 0 && privacy.Length == 0)
                return o;
            // YouTube titles belong to a broadcast: the live or next scheduled one
            if (id.Length == 0) {
                var broadcast = CPH.YouTubeGetLatestMonitoredBroadcast();
                id = broadcast == null ? "" : broadcast.Id ?? "";
            }
            if (id.Length == 0) {
                if (title.Length > 0)
                    o.Title = "nobroadcast";
                if (category.Length > 0)
                    o.Category = "nobroadcast";
                if (description.Length > 0)
                    o.Description = "nobroadcast";
                if (privacy.Length > 0)
                    o.Privacy = "nobroadcast";
                return o;
            }
            if (title.Length > 0)
                o.Title = CPH.YouTubeSetTitle(title, id) ? "ok" : "failed";
            if (description.Length > 0)
                o.Description = CPH.YouTubeSetDescription(description, id) ? "ok" : "failed";
            if (category.Length > 0)
                o.Category = CPH.YouTubeSetCategory(category, id) ? "ok" : "failed";
            // Last, so a stream that becomes public already has its new title
            if (privacy.Length > 0)
                o.Privacy = CPH.YouTubeSetPrivacy(privacy, id) ? "ok" : "failed";
        } catch (Exception e) {
            Fail(o, e, title, category);
            if (description.Length > 0 && o.Description == "skipped")
                o.Description = "failed";
            if (privacy.Length > 0 && o.Privacy == "skipped")
                o.Privacy = "failed";
        }
        return o;
    }

    // The broadcast Streamer.bot knows about, so DragonCast can show its visibility
    string Broadcast()
    {
        try {
            var b = CPH.YouTubeGetLatestMonitoredBroadcast();
            if (b == null || string.IsNullOrEmpty(b.Id))
                return "{}";
            return "{\"id\":" + Quote(b.Id) + ",\"title\":" + Quote(b.Title) + ",\"description\":" +
                   Quote(b.Description) + ",\"categoryId\":" + Quote(b.CategoryId) + ",\"privacy\":" + Quote(b.Privacy) + ",\"status\":" + Quote(b.Status) + "}";
        } catch (Exception e) {
            CPH.LogInfo("[DragonCast Stream-Info] YouTube broadcast: " + e.GetType().Name + ": " + e.Message);
            return "{}";
        }
    }

    // Twitch's category search (Helix), with the token Streamer.bot hands to actions
    void Search(string requestId, string query)
    {
        var items = new List<string>();
        string error = "";
        try {
            string clientId = CPH.TwitchClientId;
            string token = CPH.TwitchOAuthToken;
            if (string.IsNullOrEmpty(clientId) || string.IsNullOrEmpty(token)) {
                error = "notwitch";
            } else if (query.Length > 0) {
                if (token.StartsWith("oauth:"))
                    token = token.Substring(6);
                var request = (HttpWebRequest)WebRequest.Create(
                    "https://api.twitch.tv/helix/search/categories?first=20&query=" + Uri.EscapeDataString(query));
                request.Headers["Client-Id"] = clientId;
                request.Headers["Authorization"] = "Bearer " + token;
                request.Timeout = 8000;
                string body;
                using (var response = (HttpWebResponse)request.GetResponse())
                using (var reader = new StreamReader(response.GetResponseStream(), Encoding.UTF8))
                    body = reader.ReadToEnd();
                var root = new JsonReader(body).Value() as Dictionary<string, object>;
                object data;
                if (root != null && root.TryGetValue("data", out data) && data is List<object>) {
                    foreach (object entry in (List<object>)data) {
                        var c = entry as Dictionary<string, object>;
                        if (c == null)
                            continue;
                        items.Add("{\"id\":" + Quote(Field(c, "id")) + ",\"name\":" + Quote(Field(c, "name")) +
                                  ",\"boxArt\":" + Quote(Field(c, "box_art_url")) + "}");
                    }
                }
            }
        } catch (WebException e) {
            var response = e.Response as HttpWebResponse;
            error = response != null ? "HTTP " + (int)response.StatusCode : e.Message;
            CPH.LogInfo("[DragonCast Stream-Info] category search: " + error);
        } catch (Exception e) {
            error = e.Message;
            CPH.LogInfo("[DragonCast Stream-Info] category search: " + e.GetType().Name + ": " + e.Message);
        }
        CPH.WebsocketBroadcastJson("{\"dragoncast\":\"category-search\",\"requestId\":" + Quote(requestId) +
                                   ",\"query\":" + Quote(query) + ",\"results\":[" + string.Join(",", items) +
                                   "],\"error\":" + Quote(error) + "}");
    }

    static string Field(Dictionary<string, object> o, string name)
    {
        object v;
        return o.TryGetValue(name, out v) && v != null ? v.ToString() : "";
    }

    // Just enough JSON for Twitch's answer: objects, arrays, strings; other values as text
    class JsonReader
    {
        readonly string s;
        int i;

        public JsonReader(string text) { s = text ?? ""; }

        public object Value()
        {
            Skip();
            if (i >= s.Length)
                throw new FormatException("JSON ended early");
            char c = s[i];
            if (c == '{') {
                i++;
                var o = new Dictionary<string, object>();
                Skip();
                if (Peek() == '}') { i++; return o; }
                while (true) {
                    Skip();
                    string key = Str();
                    Skip();
                    Expect(':');
                    o[key] = Value();
                    Skip();
                    if (Peek() == ',') { i++; continue; }
                    Expect('}');
                    return o;
                }
            }
            if (c == '[') {
                i++;
                var a = new List<object>();
                Skip();
                if (Peek() == ']') { i++; return a; }
                while (true) {
                    a.Add(Value());
                    Skip();
                    if (Peek() == ',') { i++; continue; }
                    Expect(']');
                    return a;
                }
            }
            if (c == '"')
                return Str();
            int start = i;
            while (i < s.Length && ",}] \t\r\n".IndexOf(s[i]) < 0)
                i++;
            return s.Substring(start, i - start);
        }

        string Str()
        {
            Expect('"');
            var sb = new StringBuilder();
            while (Peek() != '"') {
                char c = s[i++];
                if (c != '\\') {
                    sb.Append(c);
                    continue;
                }
                char e = s[i++];
                switch (e) {
                case 'n': sb.Append('\n'); break;
                case 'r': sb.Append('\r'); break;
                case 't': sb.Append('\t'); break;
                case 'b': sb.Append('\b'); break;
                case 'f': sb.Append('\f'); break;
                case 'u': sb.Append((char)Convert.ToInt32(s.Substring(i, 4), 16)); i += 4; break;
                default: sb.Append(e); break;
                }
            }
            i++;
            return sb.ToString();
        }

        char Peek()
        {
            if (i >= s.Length)
                throw new FormatException("JSON ended early");
            return s[i];
        }

        void Skip()
        {
            while (i < s.Length && char.IsWhiteSpace(s[i]))
                i++;
        }

        void Expect(char c)
        {
            if (Peek() != c)
                throw new FormatException("JSON: expected " + c);
            i++;
        }
    }

    // What was asked for and not done yet failed with the exception
    void Fail(Outcome o, Exception e, string title, string category)
    {
        if (title.Length > 0 && o.Title == "skipped")
            o.Title = "failed";
        if (category.Length > 0 && o.Category == "skipped")
            o.Category = "failed";
        o.Error = e.Message;
        CPH.LogInfo("[DragonCast Stream-Info] " + e.GetType().Name + ": " + e.Message);
    }

    string Arg(string name)
    {
        object value;
        if (CPH.TryGetArg(name, out value) && value != null)
            return value.ToString();
        return "";
    }

    bool Flag(string name)
    {
        string v = Arg(name).Trim().ToLowerInvariant();
        return v == "true" || v == "1" || v == "yes";
    }

    string Pick(string name, string fallback)
    {
        string own = Arg(name).Trim();
        return own.Length > 0 ? own : fallback;
    }

    static string Json(string platform, Outcome o)
    {
        return Quote(platform) + ":{\"title\":" + Quote(o.Title) + ",\"category\":" + Quote(o.Category) +
               ",\"description\":" + Quote(o.Description) + ",\"privacy\":" + Quote(o.Privacy) + ",\"name\":" + Quote(o.Name) + ",\"error\":" + Quote(o.Error) + "}";
    }

    static string Quote(string s)
    {
        var sb = new StringBuilder("\"");
        foreach (char c in s ?? "") {
            switch (c) {
            case '"': sb.Append("\\\""); break;
            case '\\': sb.Append("\\\\"); break;
            case '\n': sb.Append("\\n"); break;
            case '\r': sb.Append("\\r"); break;
            case '\t': sb.Append("\\t"); break;
            default:
                if (c < 0x20)
                    sb.Append("\\u" + ((int)c).ToString("x4"));
                else
                    sb.Append(c);
                break;
            }
        }
        return sb.Append('"').ToString();
    }
}
