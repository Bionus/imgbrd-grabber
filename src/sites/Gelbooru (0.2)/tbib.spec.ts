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

describe("Gelbooru (0.2) JSON post details", () => {
    const file_url = "https://tbib.org/images/1581/example.png";
    const tags = [
        { name: "scenery", type: "general", count: 12 },
        { name: "highres", type: "meta", count: 34 },
        { name: "undertale", type: "copyright", count: 56 },
    ];

    it("reads tag_info as an object with the tag names as keys", () => {
        const tag_info = {
            scenery: { count: 12, type: "tag" },
            highres: { count: 34, type: "metadata" },
            undertale: { count: 56, type: "copyright" },
        };

        const json = JSON.stringify([{ id: 1, file_url, tag_info }]);
        expect(source.apis.json.details!.parse(json, 200)).toMatchObject({ file_url, tags });
    });

    it("reads tag_info as a list of tags", () => {
        const tag_info = [
            { tag: "scenery", count: 12, type: "tag" },
            { tag: "highres", count: 34, type: "metadata" },
            { tag: "undertale", count: 56, type: "copyright" },
        ];

        const json = JSON.stringify([{ id: 1, file_url, tag_info }]);
        expect(source.apis.json.details!.parse(json, 200)).toMatchObject({ file_url, tags });
    });
});
