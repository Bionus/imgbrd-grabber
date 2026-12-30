---
title: Metadata
---


## Introduction

You might want to store a post's information not in the downloaded file's filename, but instead inside its metadata. This usually allows better searching, and avoid filesystem filename length limits.



## Windows Property System

Only available on Windows due to the nature of those properties.

Only available on a few extensions by default (JPG / MP4, not PNG / GIF / WEBM). If you want this to work on every extension, you should use something like [FileMeta](https://github.com/Dijji/FileMeta).

Example of commonly used property names (non-exhaustive):

* System.Author
* System.Keywords
* System.Comment

The full list can be found here:  
<https://docs.microsoft.com/en-us/windows/win32/properties/props>

Here's a basic example of what is possible to do:

![metadata](img/metadata-propsys.png)



## Exiftool

You first need to download Exiftool and put it in a place where Grabber can find it. Either in your PATH or in the installation folder.

Only available on extensions supported by Exiftool. Note that even with this name, Exiftool does not only support EXIF, but also IPTC, XMP, and ICC, as well as some others format-dependent options.

Example of commonly used property names (non-exhaustive):

* IPTC.Keywords
* XMP.Creator

The full list can be found here:  
<https://exiftool.org/#supported>

Note that you don't necessarily need to put the IPTC/XMP prefix, as Exiftool will find it automatically (checking in this order: EXIF, IPTC, XMP).

Here's a basic example of what is possible to do:

![metadata](img/metadata-exiftool.png)

### Sidecar files

The sidecar file settings allows you to control whether Grabber will write to XMP sidecar files or not. There are a few options:

* **Disabled**: will not write any sidecar files
* **On error**: will write the sidecar files if the program failed to write to the original file (useful for file formats that do not support metadata)
* **Both sidecar and original**: will write to both the original file and the sidecar file
* **Only sidecar**: will only write to the sidecar file, without touching the original file

By default, Grabber will use your filename to generate the sidecar file, appending the XMP extension to it. So for example, `image.jpg` will have a sidecar file called `image.jpg.xmp`. Some other programs prefer the `image.xmp` format (without the original extension), so you can check the "Do not include original extension in sidecar file names" setting if you prefer that format.



## Repair sidecars

Choose **Tools > Repair sidecars**. The **Folder** field starts with your save folder. You can paste a different path without changing your save settings.

Grabber checks files in its MD5 list using the Exiftool extensions and sidecar naming option under **Options > Save > Metadata**. Enable the metadata database, select **Only sidecar** and configure at least one Exiftool property first.

By default, Grabber repairs missing and empty XMP files. Select **Also update existing sidecars** to refresh every matching XMP, regardless of age. This works even when **Update the metadata of existing files** is off. The checkbox starts unchecked each time you open the dialog.

For `photo.jpg`, Grabber checks both `photo.xmp` and `photo.jpg.xmp`. **Do not include original extension in sidecar file names** selects the first name when checked and the second when unchecked.

If only the other name exists, Grabber offers to rename it after the scan. A rename keeps the contents intact unless the file is empty or you selected **Also update existing sidecars**. If both names exist, Grabber keeps both and only repairs or updates the configured one.

Click **Start** to scan the folder and its subfolders. Grabber shows the count and asks for confirmation before writing. It uses your current Exiftool properties and the metadata saved for each MD5, without fetching posts again. Updating an existing XMP can overwrite manual edits to those properties.

The first stored post with a configured source supplies single-post tokens, including any saved gallery information. Merged tokens include all known sources. Grabber reads missing image dimensions from the local file when it can. Video dimensions may be unavailable. If your JavaScript template uses orientation, check that both `width` and `height` are positive first.

The tool leaves the media and its dates unchanged. It skips symbolic links to XMP files, ambiguous MD5 records and files without usable metadata. Grabber skips a rename if either name could belong to another media file, even one outside the MD5 list. For example, `photo.jpg` and `photo.png` can both use `photo.xmp`. You can cancel and run the tool again later.


## Updating metadata of existing files

By default, files that already exist are skipped. If you enabled the [metadata database](#metadata-database), you can check "Update the metadata of existing files": Grabber will then load the details of the post and write its metadata again (Windows properties, Exiftool and XMP sidecar files), without downloading the file again. This applies both to files that exist at the destination and to files found elsewhere when [duplicate files](duplicate-files.md) are set to "Don't save".

Grabber tracks each file by MD5 and updates it once per post ID on each website. Two posts on the same website can each contribute tags for the same file. For example, an image downloaded from Danbooru then found on Gelbooru will be updated once with Gelbooru's tags. If you have several copies of the same image, only the ones at the destination of the current download are updated, or all of them if it is skipped because of the "Don't save" setting.

Since tags mostly change shortly after a post is uploaded, you can also check "Also refresh posts younger than" a given number of days: posts already fetched from the current website are then updated again while they are younger than that. Grabber uses the current post date, including its saved date if a search omits it. If the post has none, the oldest post date of the other websites the file was found on is used, and otherwise the file's modification date.

| Post for this file on this website | Refresh disabled | Refresh enabled |
|---|---|---|
| New post ID | Updated once | Updated once |
| Previously recorded post ID | Skipped | Updated if the post is younger than the given number of days |

When the metadata database is enabled, the viewer checks the file before using it as a local copy. A matching filename alone cannot identify a post. Grabber checks the content of unregistered files against the source MD5. It trusts existing MD5 registrations because writing metadata can change the file's hash. If you replace a file at a registered path, a stale entry can cause Grabber to update the replacement.

Updating metadata does not reset the dates of the file: they are set again according to the "File date" setting (see [File date](#file-date)), or back to their previous value if it is "Download date". With "Source date", this is the post date on the website the metadata is updated from. With "Original date", the file date can become older if the file was found on a website where it was posted earlier.

With **Only sidecar**, Grabber checks the XMP when it finds existing media. It rebuilds a missing or empty XMP even when updates to existing files are off. This automatic repair leaves the media and any non-empty XMP alone.

When **Update the metadata of existing files** is on, a metadata update replaces the XMP even if another program wrote it during the transfer. The overwrite settings for media conversion do not affect XMP files.

For a new post, **Both sidecar and original** requires both writes to succeed. With updates enabled, Grabber retries a failed write on the next save, even if the media was downloaded successfully. For formats that cannot store embedded metadata, choose **On error** or **Only sidecar** to avoid repeated attempts.

If you omit the original extension, `photo.jpg` and `photo.png` both use `photo.xmp`. When two eligible files share that name, Grabber skips the metadata update for an existing file. For a new download, it saves the media and leaves the shared sidecar alone. If `photo.xmp` already exists, Grabber also checks common image and video extensions with the same base name, even if you have since removed them from your settings. Include the extension to give each file its own sidecar.

When you configure a **Temporary directory** in the Save settings, Grabber processes downloads and edits working copies there. For existing files, it copies the media only when the update can write metadata into it.

Grabber writes each result to a unique temporary file in the destination folder, such as `.grabber-XXXXXX.png.tmp` or `.grabber-XXXXXX.xmp.tmp`. It closes the file and checks its size and MD5 before renaming it. The destination drive needs space for both copies and must support renaming over existing files.

For an existing file, Grabber checks both transfers before replacing either file. It cancels the update if the original media changed in size or modification time. Grabber renames the media and XMP separately. If the second rename fails, the media may already contain the new metadata.

Grabber also checks the final XMP against the working copy. If a transfer, file verification or rename fails, Grabber keeps the working copy and logs its location. The purge at startup removes these copies once their work directory is older than 7 days. With updates enabled, a new post remains eligible for retry.

With the metadata database off, retrying a ugoira conversion from a saved ZIP only converts the animation. With the database on, Grabber writes metadata to the animation and records the post for offline repair if the ZIP matches a known MD5 for that post. This applies even when updates to existing files are off, because the animation is new. If you keep the ZIP, later metadata updates and missing-sidecar repairs check the converted animation against the registered MD5 before writing to it. Updating metadata does not run commands or write log files again.


## Metadata database

If you check "Keep a database of the metadata of all the sources of each file", Grabber stores post and gallery information in `metadata.sqlite` in your profile folder. Files are identified by their MD5, so the same file found on several websites will have one row per post on each website.

When a website such as Pixiv omits the MD5, Grabber can reuse the saved MD5 for an original image. It skips this lookup for sources that need more than a post ID to identify a post, such as a service and user on Kemono. Grabber looks up the website and post ID. For galleries, it also matches the gallery ID and the image's position within the gallery. The lookup must return exactly one MD5. A file registered for that MD5 must still exist, or the file at the expected destination must have the same MD5.

This lets Grabber resolve `%md5%` filenames without downloading the image again, even when metadata updates are off. For example, if only image 5 of 30 failed to download, Grabber can skip the other 29 when you retry the gallery.

If the file is in another location, your [duplicate file settings](duplicate-files.md) still apply. **Save** downloads a new copy, **Copy** uses the local file and **Don't save** skips it. If the website replaces an image under the same post ID and gallery position, Grabber may keep using the previous version until it learns of the change.

Metadata templates and **Repair sidecars** can use `%gallery.id%`, `%gallery.name%`, `%gallery.date%`, `%gallery.position%` and `%gallery.count%` when available. The position starts at 1. The gallery date keeps its original UTC offset, so `%gallery.date:format=yyyy%/%gallery.date:format=MM%` gives the same year and month during offline repair. A missing gallery date stays empty.

Grabber adds the gallery columns to existing databases automatically. When a later download finds the same file, website and post with more gallery information, Grabber fills in the missing fields even if it skips the file or the post is too old to refresh. This step leaves the media, existing XMP files and other post data alone. It uses the gallery information available during the download and makes no extra requests.

Some websites supply tags or a date only on the post details page. Grabber loads those details for the database even if your filename and metadata templates do not use them. If the request fails, **Save As** in the viewer can still copy local media. Grabber keeps the previous database record and uses its tags for merged tokens when the search result has none.

If updating existing files is off, Grabber keeps the source record for a successful download even when writing metadata fails. This lets you merge the tags or repair a missing sidecar later. If you turn updates on later, the post counts as already recorded.

This allows using tokens that combine the information of all the websites a file was found on, which is mostly useful in metadata:

* `%websites%` lists the websites where Grabber found the file. `%websitenames%` lists their display names.
* `%websiteids%` pairs each website with its post ID. Use `%websiteids:unsafe%` in metadata templates to keep the colon in `site:id`. Otherwise, Grabber replaces it with a space or an underscore.
* `%merged_all%`, `%merged_artist%`, `%merged_character%`, etc. combine the tags of all those websites.
* `%merged_date%` is the oldest post date of all those websites, in UTC.

For example, downloading the same image from Danbooru then Gelbooru with the Exiftool property `XMP:Subject` set to `%merged_all%` will write the tags of both websites in the second file's metadata.

The `metadata` table stores `md5`, `website`, `item` (the image ID on that website), `rating`, `date` (the post date on that website, in ISO 8601 UTC), `gallery_id`, `gallery_name`, `gallery_date`, `gallery_position`, `gallery_count`, `artist`, `copyright`, `character`, `model`, `species`, `meta`, `general`, `contributor`, `photo_set`, `lore`, `tags` (all tags, including types without a column and untyped ones) and `updated_at`. Tag columns are stored as JSON arrays.


## File date

The "File date" setting (in the "Save" settings) decides which date is given to saved files:

* **Source date**: the post date on the website the file is downloaded from, or its metadata last updated from.
* **Original date**: the oldest post date of all the websites the file was found on. This requires the metadata database, otherwise it is the same as the source date.
* **Download date**: the date of the file is not changed.

If a date is missing, the next one in this list is used. For example, a file downloaded from a website that doesn't provide post dates will still get a date if it was found on another website that does.
