import { makeGrabber } from "../test-utils";
import { source } from "./model";

describe("Pixiv gallery positions", () => {
    beforeAll(makeGrabber);
    const api = source.apis.json;
    const image = { id: 123, image_urls: { medium: "preview.jpg", large: "large.jpg" } };

    it("counts a single illustration without requiring a gallery request", () => {
        const response = { illusts: [{ ...image, page_count: 1 }, { ...image, page_count: 4 }] };
        const { images } = api.search.parse(JSON.stringify(response), 200) as IParsedSearch;
        expect(images[0].gallery_count).toBe(1);
        expect(images[0].type).not.toBe("gallery");
        expect(images[1].gallery_count).toBeUndefined();
    });

    it("uses the page order even when all pages share a post ID", () => {
        const pages = ["a", "b"].map(name => ({ image_urls: { medium: name, original: name + ".jpg" } }));
        const response = { illust: { ...image, page_count: pages.length, meta_pages: pages } };
        const gallery = api.gallery!.parse(JSON.stringify(response), 200) as IParsedGallery;
        expect(gallery.imageCount).toBe(2);
        expect(gallery.images.map(img => [img.position, img.file_url])).toEqual([[1, "a.jpg"], [2, "b.jpg"]]);
    });
});
