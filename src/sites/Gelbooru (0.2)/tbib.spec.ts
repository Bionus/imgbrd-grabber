import { source } from "./model";
import { makeGrabber } from "../test-utils";

makeGrabber();

describe("Gelbooru (0.2) HTML post details with a sample", () => {
    const original = "//tbib.org//images/1581/example.png?12345";
    const sample = "//tbib.org//samples/1581/sample_example.jpg?12345";
    const image = `<img alt="post"
            src="${sample}"
            id="image"
            onclick="Note.toggle();"
            width="850"
        />`;

    it("returns the original file URL instead of the displayed sample", () => {
        const html = `<li><a href="#" onclick="Post.sample(); return false;">Resize image</a></li>
            <li><a href="${original}"
                style="font-weight: bold;">
                Original image
            </a></li>
            ${image}`;

        expect(source.apis.html.details!.parse(html, 200)).toMatchObject({ imageUrl: original });
    });

    it("returns the displayed image URL when there is no link to the original", () => {
        expect(source.apis.html.details!.parse(image, 200)).toMatchObject({ imageUrl: sample });
    });
});
