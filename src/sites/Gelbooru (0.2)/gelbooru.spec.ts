import { source } from "./model";
import { makeGrabber } from "../test-utils";

makeGrabber();

const { xml, json, html } = source.apis;

function previousPage(page: number, minId: number, maxId: number = minId): IPreviousSearch {
    return { page, minId: String(minId), minIdM1: String(minId - 1), maxId: String(maxId), maxIdP1: String(maxId + 1), minDate: "", maxDate: "" };
}

function searchUrl(api: IApi, search: string, page: number, previous?: IPreviousSearch, baseUrl: string = "https://gelbooru.com") {
    return api.search.url({ search, page }, { page, limit: 100, loggedIn: false, baseUrl }, previous);
}

describe.each([["XML", xml, ""], ["JSON", json, "&json=1"]])("Gelbooru (0.2) %s search", (name, api, suffix) => {
    const url = (pid: number, tags: string) => "/index.php?page=dapi&s=post&q=index&limit=100&pid=" + pid + "&tags=" + tags + suffix;

    it("uses the page number up to the limit of Gelbooru", () => {
        expect(searchUrl(api, "tag", 11, previousPage(10, 1234))).toEqual({ url: url(10, "tag"), isContinuation: false });
    });

    it("continues after the last ID past the limit of Gelbooru", () => {
        const expected = { url: url(0, "tag%20id%3A%3C1234"), isContinuation: true };
        expect(searchUrl(api, "tag", 12, previousPage(11, 1234))).toEqual(expected);
        expect(searchUrl(api, "tag", 112, previousPage(111, 1234))).toEqual(expected);
    });

    it("returns the same page when reloading it past the limit of Gelbooru", () => {
        expect(searchUrl(api, "tag", 12, previousPage(12, 1234, 1333))).toEqual({ url: url(0, "tag%20id%3A%3C1334"), isContinuation: true });
    });

    it.each([
        ["no previous page", undefined],
        ["the next page", previousPage(13, 1234)],
        ["an empty previous page", previousPage(11, 0)],
        ["an empty page to reload", previousPage(12, 0)],
    ])("cannot go past the limit of Gelbooru with %s", (_, previous) => {
        expect(searchUrl(api, "tag", 12, previous)).toEqual({ error: "You need valid previous page information to browse that far" });
    });

    it("only continues after the last ID if the results are sorted by descending ID", () => {
        const previous = previousPage(11, 1234);
        expect(searchUrl(api, "tag order:score", 12, previous)).toEqual({ url: url(11, "tag%20sort%3Ascore"), isContinuation: false });
        expect(searchUrl(api, "sort:id:asc", 12, previous)).toEqual({ url: url(11, "sort%3Aid%3Aasc"), isContinuation: false });
        expect(searchUrl(api, "sort:id:desc", 12, previous)).toEqual({ url: url(0, "sort%3Aid%3Adesc%20id%3A%3C1234"), isContinuation: true });
    });

    it("uses the page number for longer on other sites", () => {
        const baseUrl = "https://safebooru.org";
        expect(searchUrl(api, "tag", 2001, previousPage(2000, 1234), baseUrl)).toEqual({ url: url(2000, "tag"), isContinuation: false });
        expect(searchUrl(api, "tag", 2002, previousPage(2001, 1234), baseUrl)).toEqual({ url: url(0, "tag%20id%3A%3C1234"), isContinuation: true });
    });

    it("cannot search favorites", () => {
        expect(searchUrl(api, "fav:123", 1)).toEqual({ error: name + " API cannot search favorites" });
    });

    it("explains when the page is too far", () => {
        expect(api.search.parse("Too deep! Pull it back some.", 200)).toEqual({ error: "Page too far" });
    });
});

describe("Gelbooru (0.2) HTML search", () => {
    const url = (pid: number, tags: string) => "https://gelbooru.com/index.php?page=post&s=list&tags=" + tags + "&pid=" + pid;

    it("uses the page number up to the limit", () => {
        expect(searchUrl(html, "tag", 477, previousPage(476, 1234))).toEqual({ url: url(19992, "tag"), isContinuation: false });
    });

    it("continues after the last ID past the limit", () => {
        expect(searchUrl(html, "tag", 478, previousPage(477, 1234))).toEqual({ url: url(0, "tag%20id%3A%3C1234"), isContinuation: true });
    });

    it("continues after the last ID past the limit of the API, which has another page size", () => {
        expect(searchUrl(html, "tag", 11, previousPage(10, 1234))).toEqual({ url: url(420, "tag"), isContinuation: false });
        expect(searchUrl(html, "tag", 12, previousPage(11, 1234))).toEqual({ url: url(0, "tag%20id%3A%3C1234"), isContinuation: true });
    });

    it("uses the page number past the limit of the API without a previous page", () => {
        expect(searchUrl(html, "tag", 12)).toEqual({ url: url(462, "tag"), isContinuation: false });
    });

    it("does not continue after the last ID with another order", () => {
        expect(searchUrl(html, "tag sort:score", 478, previousPage(477, 1234))).toEqual({ url: url(20034, "tag%20sort%3Ascore"), isContinuation: false });
    });

    it("needs the previous page to go past the limit", () => {
        expect(searchUrl(html, "tag", 478)).toEqual({ error: "You need valid previous page information to browse that far" });
    });

    it.each(["Unable to search this deep in temporarily.", "Unable to go this deep in pagination."])("explains when the page is too far: %s", (message) => {
        expect(html.search.parse("<p>" + message + "</p>", 200)).toEqual({ error: "Page too far" });
    });
});
