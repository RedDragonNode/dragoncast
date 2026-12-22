using System;
using System.Collections.Generic;
using System.Text;

// DragonCast Stream-Info
// Sets stream title and category on Twitch, Kick and YouTube at once, with the
// accounts signed in to Streamer.bot. The DragonCast "Stream Info" dock in OBS
// starts this action over the WebSocket server (DoAction) and passes:
//   dcRequestId                     id that comes back with the result
//   dcTitle, dcCategory             title and category for every platform
//   dcTwitch, dcKick, dcYouTube     "true" for each platform to change
//   dcTitleTwitch/Kick/YouTube      own title for one platform (empty: dcTitle)
//   dcCategoryTwitch/Kick           own category for one platform (empty: dcCategory)
//   dcYouTubeCategory               YouTube category name, e.g. "Gaming" (empty: unchanged)
// An empty title or category leaves that value unchanged.
// The result goes back to DragonCast as a WebSocket broadcast (General.Custom):
//   {"dragoncast":"streaminfo-result","requestId":"...","results":{"twitch":{...},...}}
// with "title" and "category" each "ok", "failed", "notfound", "nobroadcast" or
// "skipped", and "error" holding Streamer.bot's message when something threw.
//
// Part of DragonCast (GPL v2 or later) - https://github.com/RedDragonNode/dragoncast
public class CPHInline
{
    class Outcome
    {
        public string Title = "skipped";
        public string Category = "skipped";
        public string Name = "";
        public string Error = "";
    }

    public bool Execute()
    {
        string requestId = Arg("dcRequestId");
        string title = Arg("dcTitle").Trim();
        string category = Arg("dcCategory").Trim();
        var results = new List<string>();

        if (Flag("dcTwitch"))
            results.Add(Json("twitch", Twitch(Pick("dcTitleTwitch", title), Pick("dcCategoryTwitch", category))));
        if (Flag("dcKick"))
            results.Add(Json("kick", Kick(Pick("dcTitleKick", title), Pick("dcCategoryKick", category))));
        if (Flag("dcYouTube"))
            results.Add(Json("youtube", YouTube(Pick("dcTitleYouTube", title), Arg("dcYouTubeCategory").Trim())));

        CPH.WebsocketBroadcastJson("{\"dragoncast\":\"streaminfo-result\",\"requestId\":" + Quote(requestId) +
                                   ",\"results\":{" + string.Join(",", results) + "}}");
        return true;
    }

    Outcome Twitch(string title, string category)
    {
        var o = new Outcome();
        try {
            if (title.Length > 0)
                o.Title = CPH.SetChannelTitle(title) ? "ok" : "failed";
            if (category.Length > 0) {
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

    Outcome YouTube(string title, string category)
    {
        var o = new Outcome();
        try {
            if (title.Length == 0 && category.Length == 0)
                return o;
            // YouTube titles belong to a broadcast: the live or next scheduled one
            var broadcast = CPH.YouTubeGetLatestMonitoredBroadcast();
            if (broadcast == null || string.IsNullOrEmpty(broadcast.Id)) {
                if (title.Length > 0)
                    o.Title = "nobroadcast";
                if (category.Length > 0)
                    o.Category = "nobroadcast";
                return o;
            }
            if (title.Length > 0)
                o.Title = CPH.YouTubeSetTitle(title, broadcast.Id) ? "ok" : "failed";
            if (category.Length > 0)
                o.Category = CPH.YouTubeSetCategory(category, broadcast.Id) ? "ok" : "failed";
        } catch (Exception e) {
            Fail(o, e, title, category);
        }
        return o;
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
               ",\"name\":" + Quote(o.Name) + ",\"error\":" + Quote(o.Error) + "}";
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
