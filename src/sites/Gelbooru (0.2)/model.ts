const tagTypeMap: Record<string, string> = {
    "tag": "general",
    "metadata": "meta",
};

// Realbooru: tag links in <div id="tagLink">, typed by their class
const tagLinkClassMap: Record<string, string> = {
    "tag-type-general": "general",
    "general": "general",
    "artist": "artist",
    "copyright": "copyright",
    "character": "character",
    "model": "model",
    "metadata": "meta",
};

function parseTagLinks(src: string): ITag[] {
    const start = src.search(/<div[^>]*\sid=["']?tagLink["'\s>]/i);
    if (start === -1) {
        return [];
    }

    // Find the matching "</div>", taking nested divs into account
    const divRx = /<(\/?)div\b[^>]*>/gi;
    divRx.lastIndex = start;
    let depth = 0;
    let end = src.length;
    let div: RegExpExecArray | null;
    while ((div = divRx.exec(src)) !== null) {
        depth += div[1] ? -1 : 1;
        if (depth === 0) {
            end = div.index;
            break;
        }
    }
    const block = src.substring(start, end);

    const tags: ITag[] = [];
    const uniques: Record<string, boolean> = {};
    const rx = /<a\s[^>]*\bclass=["']([^"']*)["'][^>]*>([\s\S]*?)<\/a>/gi;
    let match: RegExpExecArray | null;
    while ((match = rx.exec(block)) !== null) {
        let type: string | undefined;
        for (const cls of match[1].trim().split(/\s+/)) {
            type = type || tagLinkClassMap[cls.toLowerCase()];
        }
        const name = match[2].replace(/<[^>]*>/g, "").trim();
        if (!type || !name || Object.prototype.hasOwnProperty.call(uniques, name)) {
            continue;
        }
        tags.push({ name, type });
        uniques[name] = true;
    }
    return tags;
}

const months = ["jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"];

function parseRealbooruDate(src: string): string | undefined {
    // Realbooru: "Posted at Jan, 01 2025 by", with an optional time
    const match = src.match(/Posted at\s+([a-z]{3})[a-z]*\.?,?\s+(\d{1,2}),?\s+(\d{4})(?:,?\s+(\d{1,2}):(\d{2}))?/i);
    if (match) {
        const month = months.indexOf(match[1].toLowerCase()) + 1;
        if (month > 0) {
            const pad = (val: string | number | undefined): string => ("0" + (val ?? 0)).slice(-2);
            return match[3] + "/" + pad(month) + "/" + pad(match[2]) + " " + pad(match[4]) + ":" + pad(match[5]);
        }
    }

    return undefined;
}

interface ITagInfo {
    tag: string;
    type: string;
    count: number;
}

function completeImage(img: IImage): IImage {
    img.author = (img as any).owner;

    if ("tag_info" in img) {
        // Some sites return a list of tags, others an object with the tag names as keys
        const raw: ITagInfo[] | Record<string, Omit<ITagInfo, "tag">> = img["tag_info"] as any;
        const tagInfo: ITagInfo[] = Array.isArray(raw)
            ? raw
            : Object.keys(raw).map((tag) => ({ tag, type: raw[tag].type, count: raw[tag].count }));
        img.tags = tagInfo.map((tag) => ({
            name: tag.tag,
            type: tagTypeMap[tag.type] || tag.type,
            count: tag.count,
        }));
    }

    if ((!img.file_url || img.file_url.length < 5) && img.preview_url) {
        img.file_url = img.preview_url
            .replace("/thumbnails/", "/images/")
            .replace("/thumbnail_", "/");
    }

    return img;
}

// Number of posts that can be skipped using the page number
const maxHtmlOffset = 20000;
const maxApiOffset = 200000; // On most sites, further pages all return the same posts
const maxGelbooruApiOffset = 1000; // Further pages return an error

function isGelbooru(baseUrl: string): boolean {
    return /^https?:\/\/(?:www\.)?gelbooru\.com(?:\/|$)/i.test(baseUrl);
}

/**
 * Get the ID that all the results of a page must be below, from the page before it or from the same page when reloading it.
 * The IDs are "0" if that page had no results or could not be loaded.
 */
function getMaxId(page: number, previous: IPreviousSearch | undefined): string | undefined {
    if (previous && previous.page === page - 1 && previous.minId !== "0") {
        return previous.minId;
    }
    if (previous && previous.page === page && previous.maxId !== "0") {
        return previous.maxIdP1;
    }
    return undefined;
}

/**
 * Get the filter to add to a search to continue after the last ID of the previous page.
 * It is empty if the page number can be used, or if the results are not sorted from the newest to the oldest ID.
 */
function getIdFilter(search: string, page: number, perPage: number, maxOffset: number, previous: IPreviousSearch | undefined): string {
    if ((page - 1) * perPage <= maxOffset || /(?:^| )sort:(?!id:desc(?: |$))/i.test(search)) {
        return "";
    }
    const maxId = getMaxId(page, previous);
    if (maxId === undefined) {
        throw new Error("You need valid previous page information to browse that far");
    }
    return " id:<" + maxId;
}

function getApiSearchUrl(api: string, query: ISearchQuery, opts: IUrlOptions, previous: IPreviousSearch | undefined, suffix: string = ""): IRequest | IError {
    const search: string = query.search.replace(/(^| )order:/gi, "$1sort:");
    if (/(?:^| )fav:(\d+)(?:$| )/.test(search)) {
        return { error: api + " API cannot search favorites" };
    }

    try {
        const maxOffset = isGelbooru(opts.baseUrl) ? maxGelbooruApiOffset : maxApiOffset;
        const idFilter = getIdFilter(search, query.page, opts.limit, maxOffset, previous);
        const pid = idFilter ? 0 : query.page - 1;
        return {
            url: "/index.php?page=dapi&s=post&q=index&limit=" + opts.limit + "&pid=" + pid + "&tags=" + encodeURIComponent(search + idFilter) + suffix,
            isContinuation: idFilter !== "",
        };
    } catch (e: any) {
        return { error: e.message };
    }
}

// The API returns this error as plain text
function isApiPageTooFar(src: string): boolean {
    return /^\s*Too deep!/i.test(src);
}

export const source: ISource = {
    name: "Gelbooru (0.2)",
    modifiers: ["rating:general", "rating:safe", "rating:questionable", "rating:explicit", "user:", "fav:", "fastfav:", "md5:", "source:", "id:", "width:", "height:", "score:", "mpixels:", "filesize:", "date:", "gentags:", "arttags:", "chartags:", "copytags:", "approver:", "parent:", "sub:", "order:id", "order:id_desc", "order:score", "order:score_asc", "order:mpixels", "order:mpixels_asc", "order:filesize", "order:landscape", "order:portrait", "order:favcount", "order:rank", "parent:none", "unlocked:rating", "sort:updated", "sort:id", "sort:score", "sort:rating", "sort:user", "sort:height", "sort:width", "sort:parent", "sort:source", "sort:updated"],
    tagFormat: {
        case: "lower",
        wordSeparator: "_",
    },
    searchFormat: {
        and: " ",
    },
    auth: {
        url:  {
            type: "url",
            fields: [
                {
                    id: "userId",
                    key: "user_id",
                },
                {
                    id: "apiKey",
                    key: "api_key",
                },
            ],
        },
        session: {
            type: "post",
            url: "/index.php?page=account&s=login&code=00",
            fields: [
                {
                    id: "pseudo",
                    key: "user",
                },
                {
                    id: "password",
                    key: "pass",
                    type: "password",
                },
            ],
            check: {
                type: "cookie",
                key: "user_id",
            },
        },
    },
    apis: {
        xml: {
            name: "XML",
            auth: [],
            maxLimit: 100,
            search: {
                url: (query: ISearchQuery, opts: IUrlOptions, previous: IPreviousSearch | undefined): IRequest | IError => {
                    return getApiSearchUrl("XML", query, opts, previous);
                },
                parse: (src: string): IParsedSearch | IError => {
                    if (isApiPageTooFar(src)) {
                        return { error: "Page too far" };
                    }

                    const parsed = Grabber.parseXML(src);
                    if (!parsed) {
                        return { error: "Invalid XML response" };
                    }

                    // Handle error messages
                    if (parsed?.["response"]?.["@attributes"]?.["success"] === "false") {
                        return { error: parsed["response"]["@attributes"]["reason"] };
                    }
                    if ("error" in parsed) {
                        const error = parsed["error"];
                        return { error: typeof error === "string" ? error : String(error["#text"] || "Unknown API error") };
                    }

                    // Validate the shape of the response
                    if (!parsed?.["posts"]) {
                        return { error: "Invalid XML response (no posts found)" };
                    }

                    const data = Grabber.makeArray(parsed.posts.post);
                    const images: IImage[] = [];
                    for (const image of data) {
                        if (image && "id" in image) {
                            images.push(completeImage(Grabber.typedXML(image)));
                        } else if (image && "@attributes" in image) {
                            images.push(completeImage(image["@attributes"]));
                        }
                    }

                    return {
                        images,
                        imageCount: parsed.posts["@attributes"]?.["count"],
                    };
                },
            },
        },
        json: {
            name: "JSON",
            auth: [],
            maxLimit: 100,
            search: {
                url: (query: ISearchQuery, opts: IUrlOptions, previous: IPreviousSearch | undefined): IRequest | IError => {
                    return getApiSearchUrl("JSON", query, opts, previous, "&json=1");
                },
                parse: (src: string): IParsedSearch | IError => {
                    if (isApiPageTooFar(src)) {
                        return { error: "Page too far" };
                    }

                    let parsed = JSON.parse(src);

                    // Handle error messages
                    if (typeof parsed === "string") {
                        return { error: parsed };
                    }

                    // Handle the old format
                    if (Array.isArray(parsed)) {
                        parsed = {
                            "@attributes": {},
                            "post": parsed,
                        };
                    }

                    const images: IImage[] = [];
                    for (const image of parsed["post"]) {
                        images.push(completeImage(image));
                    }

                    return {
                        images,
                        imageCount: parsed["@attributes"]["count"],
                    };
                },
            },
            details: {
                url: (id: string, md5: string, opts: IUrlDetailsOptions): string => {
                    return "/index.php?page=dapi&s=post&q=index&id=" + id + "&fields=tag_info&json=1";
                },
                parse: (src: string): IImage => {
                    const parsed = JSON.parse(src);
                    const post = "post" in parsed ? parsed["post"] : parsed;
                    const image = Array.isArray(post) ? post[0] : post;
                    return completeImage(image);
                },
            },
        },
        html: {
            name: "Regex",
            auth: [],
            forcedLimit: 42,
            search: {
                url: (query: ISearchQuery, opts: IUrlOptions, previous: IPreviousSearch | undefined): IRequest | IError | string => {
                    try {
                        const baseUrl = opts.baseUrl.replace("//api.", "//");
                        const search: string = query.search.replace(/(^| )order:/gi, "$1sort:");
                        const fav = search.match(/(?:^| )fav:(\d+)(?:$| )/);
                        if (fav) {
                            const pagePart = Grabber.pageUrl(query.page, previous, 20000, "&pid={page}", "&pid={page}", " id:<{min}&p=1", (p: number) => (p - 1) * 50);
                            return baseUrl + "/index.php?page=favorites&s=view&id=" + fav[1] + pagePart;
                        } else {
                            // The API can have loaded the previous pages with another page size, so continue after the last ID like it does
                            const isPastApiLimit = isGelbooru(baseUrl) && (query.page - 1) * opts.limit > maxGelbooruApiOffset;
                            const maxOffset = isPastApiLimit && getMaxId(query.page, previous) !== undefined ? 0 : maxHtmlOffset;
                            const idFilter = getIdFilter(search, query.page, 42, maxOffset, previous);
                            const pid = idFilter ? 0 : (query.page - 1) * 42;
                            return {
                                url: baseUrl + "/index.php?page=post&s=list&tags=" + encodeURIComponent(search + idFilter) + "&pid=" + pid,
                                isContinuation: idFilter !== "",
                            };
                        }
                    } catch (e: any) {
                        return { error: e.message };
                    }
                },
                parse: (src: string): IParsedSearch | IError => {
                    if (/Unable to (?:search|go) this deep/.test(src)) {
                        return { error: "Page too far" };
                    }
                    const pageCountRaw = Grabber.regexMatch('<a href="[^"]+pid=(?<page>\\d+)[^"]*"[^>]*>[^<]+</a>\\s*(?:<b>(?<page_2>\\d+)</b>\\s*)?(?:</div>|<br ?/>)|<a href="[^"]+pid=(?<page_3>\\d+)[^"]*"[^>]*>(?:&raquo;|>>)</a>', src);
                    const pageCount = pageCountRaw && pageCountRaw["page"];
                    const images = Grabber.regexToImages('(?:<span[^>]*(?:\\sid="?\\w(?<id>\\d+)"?)?>\\s*)?<a[^>]*(?:\\sid="?\\w(?<id_2>\\d+)"?)[^>]*>\\s*<img [^>]*(?:src|data-original)="(?<preview_url>[^"]+/thumbnail_(?<md5>[^.]+)\\.[^"]+)" [^>]*title="\\s*(?<tags>[^"]+)"[^>]*/?>\\s*</a>|<img\\s+class="preview"\\s+src="(?<preview_url_2>[^"]+/thumbnail_(?<md5_2>[^.]+)\\.[^"]+)" [^>]*title="\\s*(?<tags_2>[^"]+)"[^>]*/?>', src);
                    for (const img of images) {
                        const json = src.match(new RegExp("posts\\[" + img.id + "\\]\\s*=\\s*({[\\s*\\S]+?})"))?.[1];
                        if (json) {
                            img.rating = json.match(/["']?rating["']?\s*:\s*["']([^"']+)["']/)?.[1].toLowerCase();
                            img.score  = json.match(/["']?score["']?\s*:\s*["'](\d+)["']/)?.[1];
                            img.author = json.match(/["']?user["']?\s*:\s*["']([^'"]+)["']/)?.[1];
                        }
                    }
                    return {
                        images: images.map(completeImage),
                        tags: Grabber.regexToTags('<li class="tag-type-(?<type>[^"]+)">(?:[^<]*<a[^>]*>[^<]*</a>)*[^<]*<a[^>]*>(?<name>[^<]*)</a>[^<]*<span[^>]*>\\s*(?<count>\\d+)\\s*</span>', src),
                        pageCount: pageCount ? parseInt(pageCount, 10) / 42 + 1 : undefined,
                    };
                },
            },
            details: {
                url: (id: string, md5: string, opts: IUrlDetailsOptions): string => {
                    const baseUrl = opts.baseUrl.replace("//api.", "//");
                    return baseUrl + "/index.php?page=post&s=view&id=" + id;
                },
                parse: (src: string): IParsedDetails => {
                    const details = {
                        tags: Grabber.regexToTags('<li class="tag-type-(?<type>[^"]+)">(?:[^<]*(?:<span[^>]*>[^<]*)?<a[^>]*>[^<]*</a>(?:[^<]*</span>)?)*[^<]*<a[^>]*>(?<name>[^<]*)</a>[^<]*<span[^>]*>(?<count>\\d+)</span>[^<]*</li>', src),
                        // The displayed image can be a sample, so prefer the link to the original file
                        imageUrl: Grabber.regexToConst("url", '<a[^>]+href="(?<url>[^"]+)"[^>]*>\\s*Original image\\s*</a>', src)
                            || Grabber.regexToConst("url", '<img[^>]+src="(?<url>[^"]+)"[^>]+onclick="Note\\.toggle\\(\\);"[^>]*/>', src),
                        createdAt: src.match(/>Posted:\s*([^<]+)</i)?.[1],
                        source: src.match(/>Source:\s*<a href="([^"]+)"/i)?.[1],
                    };
                    if (details.tags.length === 0) {
                        details.tags = parseTagLinks(src);
                    }
                    if (!details.createdAt) {
                        details.createdAt = parseRealbooruDate(src);
                    }
                    return details;
                },
            },
            endpoints: {
                pool_list: {
                    name: "Pools",
                    input: {},
                    url: (query: Record<never, string>, opts: IUrlOptions): string => {
                        const pid = (opts.page - 1) * 25;
                        return "/index.php?page=pool&s=list&pid=" + String(pid);
                    },
                    parse: (src: string): IParsedSearch => {
                        const html = Grabber.parseHTML(src);

                        const images: IImage[] = [];

                        const rows = html.find("table tr");
                        for (const row of rows) {
                            const parts = row.find("td");
                            const link = parts[1].find("a")[0];
                            const id = link.attr("href").match(/id=(\d+)/)[1];

                            images.push({
                                id,
                                name: link.innerText(),
                                type: "gallery",
                                gallery_count: parts[2].innerText().match(/(\d+)\s+Images/)[1],
                                details_endpoint: {
                                    endpoint: "pool_details",
                                    input: { id },
                                },
                            })
                        }

                        return { images };
                    },
                },
                pool_details: {
                    input: {
                        id: {
                            type: "input",
                        },
                    },
                    url: (query: Record<"id", number>): string => {
                        return "/index.php?page=pool&s=show&id=" + String(query.id);
                    },
                    parse: (src: string): IParsedGallery => {
                        const images = Grabber.regexToImages('<span[^>]*(?: id="?\\w(?<id>\\d+)"?)?>\\s*<a[^>]*(?: id="?\\w(?<id_2>\\d+)"?)[^>]*>\\s*<img [^>]*(?:src|data-original)="(?<preview_url>[^"]+/thumbnail_(?<md5>[^.]+)\\.[^"]+)" [^>]*title="\\s*(?<tags>[^"]+)"[^>]*/?>\\s*</a>|<img\\s+class="preview"\\s+src="(?<preview_url_2>[^"]+/thumbnail_(?<md5_2>[^.]+)\\.[^"]+)" [^>]*title="\\s*(?<tags_2>[^"]+)"[^>]*/?>', src);
                        return {
                            images: images.map(completeImage),
                        };
                    },
                },
            },
            tagTypes: false,
            tags: {
                url: (query: ITagsQuery, opts: IUrlOptions): string => {
                    const baseUrl = opts.baseUrl.replace("//api.", "//");
                    const sorts = { count: "desc", date: "asc", name: "asc" };
                    const orderBys = { count: "index_count", date: "updated", name: "tag" };
                    const page: number = (query.page - 1) * 50;
                    return baseUrl + "/index.php?page=tags&s=list&pid=" + page + "&sort=" + sorts[query.order] + "&order_by=" + orderBys[query.order];
                },
                parse: (src: string): IParsedTags => {
                    return {
                        tags: Grabber.regexToTags('(?:<td>(?<count_2>\\d+)</td>\\s*)?<td><span class="tag-type-(?<type>[^"]+)"><a[^>]+>(?<name>.+?)</a></span>(?:\\s*<span class="tag-count">(?<count>\\d+)</span>)?</td>', src),
                    };
                },
            },
            check: {
                url: (): string => {
                    return "/";
                },
                parse: (src: string): boolean => {
                    return src.search(/Running Gelbooru(?: Beta)? 0\.2/) !== -1
                        || src.search(/Running <a[^>]*>Gelbooru<\/a>(?: Beta)? 0\.2/) !== -1;
                },
            },
        },
    },
};
