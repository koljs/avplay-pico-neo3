# 内容源：feed.json 与上游接口的对应关系

本应用不内置任何第三方接口密钥，也不带上游反编译产物。内容全部由 `feed.json` 驱动：

```
/sdcard/Android/data/com.avplay.vr/files/feed.json
```

```json
{
  "items": [
    {
      "title": "标题",
      "subtitle": "副标题（可空）",
      "stream": "https://host/path/master.m3u8",
      "poster": "https://host/path/cover.jpg",
      "headers": { "Referer": "https://host/video/123/" }
    }
  ]
}
```

| 字段 | 必填 | 说明 |
|---|---|---|
| title | 是 | 卡片标题，同时用于焦点卡下方文字 |
| subtitle | 否 | 预留（当前不渲染，可用于详情页） |
| stream | 否 | 空表示「占位卡」，点选时提示用工具栏「文件」选本地视频 |
| poster | 否 | http(s) 或本地绝对路径；缺失时用程序化渐变封面 |
| headers | 否 | 播放时附加的 HTTP 头，黄果园这类源需要 `Referer` |

## 从上游接口生成 feed.json

上游 `avplay-clone` 的 `docs/API.md`（或仓库根 `API.md`）整理了四类源。映射到本应用是这样：

### JavDB（元数据 + 磁力）

```
GET {JAVDB_API_BASE}/api/v1/search/movie?keyword=<kw>&page=1&limit=20   → 列表（含封面、编号、标题）
GET {JAVDB_API_BASE}/api/v1/movie/{code}                                → 详情
GET {JAVDB_API_BASE}/api/v1/movie/{code}/magnets                        → 磁力/网盘
```

- `title` ← 详情 `AvInfo` 的标题字段
- `poster` ← 封面地址；为空时上游会回退到硬编码图片域名
- `stream` ← JavDB 本身不提供在线流；磁力链需要先经解析器（上游 `PlaybackTargetResolver`）
  拿到直链后填入。没有解析结果就留空，卡片退化成占位卡。

### 黄果园 HuanGuo（可直接播放）

```
POST {HUANGGUO_BASE}/api/videos/{id}/episodes/{ep}/playback
     Header: Referer: {site}/video/{id}/
  → 返回播放头（m3u8 / mp4）
```

- `stream` ← 返回的播放地址
- `headers.Referer` ← `{site}/video/{id}/`（**必须**，否则 403）
- 登录态：上游用 cookie session（`/api/account/loginByPassword`），生成 feed 时要带上同一 session 拉接口。

### AV-01

```
GET {AV01_BASE}/api/v1/videos/search?lang=<code>&include_facets=true
GET {AV01_BASE}/api/v1/videos/{videoId}/manifest/master.m3u8?hb=<hb>
GET https://customers.iw01.xyz/api/v1/videos/{videoId}/cdn-access
```

- `stream` ← `master.m3u8?hb=...`（`hb` 来自 cdn-access 接口）
- `poster` ← 详情里的封面字段

### X-China / SGPi（HTML 解析源）

上游是服务端渲染 HTML + 正则解析（`XChinaParser` / `SGPiPager`）：

- `stream` ← 详情页里提取的 magnet / 网盘 / 播放地址
- `poster` ← 详情页封面

## 生成脚本骨架

```python
import json, requests

def build_feed(items):
    out = []
    for it in items:
        out.append({
            "title": it["title"],
            "subtitle": it.get("subtitle", ""),
            "stream": it.get("stream", ""),
            "poster": it.get("poster", ""),
            "headers": it.get("headers", {}),
        })
    return {"items": out}

feed = build_feed([
    # {"title": "...", "stream": "https://.../master.m3u8",
    #  "poster": "https://.../cover.jpg",
    #  "headers": {"Referer": "https://.../video/123/"}},
])

open("feed.json", "w", encoding="utf-8").write(json.dumps(feed, ensure_ascii=False, indent=2))
```

推送：

```powershell
adb push feed.json /sdcard/Android/data/com.avplay.vr/files/feed.json
adb shell am force-stop com.avplay.vr
adb shell am start -n com.avplay.vr/.MainActivity
```

## 说明

- 应用只做「读 feed.json → 拉封面 → 播 stream」，不内置任何站点逻辑、不带密钥、不做鉴权；
  需要登录态的源在生成 feed 阶段解决。
- 磁力/网盘类链接本应用不解析（VR 端没有对应 UI），需要先解析成 HTTP 流再写入 `stream`。
- `feed.json` 放在应用外部专属目录，卸载即清，不污染其它路径。
