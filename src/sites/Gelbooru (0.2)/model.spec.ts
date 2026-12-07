import { source } from "./model";
import { makeGrabber } from "../test-utils";

makeGrabber();

describe("Gelbooru (0.2) HTML post details", () => {
    it("returns the original file URL from a Rule34.xxx post", () => {
        const url = "https://wimg.rule34.xxx//images/812/example.gif?12345";
        const html = `<img src="https://wimg.rule34.xxx/thumbnails/812/thumbnail_example.jpg" />
            <img alt="post"
                src="${url}"
                id="image"
                onclick="Note.toggle();"
                width="798"
            />`;

        expect(source.apis.html.details!.parse(html, 200)).toMatchObject({ imageUrl: url });
    });
});
