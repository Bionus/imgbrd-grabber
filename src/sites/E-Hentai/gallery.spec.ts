import { makeGrabber } from "../test-utils";
import { source } from "./model";

describe("E-Hentai gallery positions", () => {
    beforeAll(makeGrabber);

    it("reads absolute positions from page links and leaves unknown positions unset", () => {
        // This fixture has no author or tag rows.
        (Grabber as any).parseHTML = () => ({ find: (selector: string) =>
            selector === "#taglist" ? [{ find: () => [] }] : [] });
        const html = ["123-41", "123-42/", "unknown"].map(page =>
            '<div class="gdtl"><a href="/s/key/' + page + '"><img src="thumb.jpg"></a></div>').join("");
        const gallery = source.apis.html.gallery!.parse(html, 200) as IParsedGallery;
        expect(gallery.images.map(img => img.position)).toEqual([41, 42, undefined]);
    });
});
