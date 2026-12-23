---
title: Pixiv
---


## Pixiv

Whatever URL is entered when adding a site with this source, it will be overriden by:

* <https://app-api.pixiv.net/> (for search / listing)
* <https://public-api.secure.pixiv.net/> (for galleries / details)

### Search syntax

* `tag1 tag2`: basic tag search
* `mode:{partial,full,tc}`: tag search type (default: `partial`)
* `bookmarks:USER_ID`: fetch a given user's bookmarks
* `user:USER_ID`: fetch art from a given user
* `is:followed`: show illustrations from artists you follow
* `type:{illust,manga}`: only load works of a given type (only applies to `user:` and empty searches)

#### Date
The date format is `YYYY-MM-DD`.

* `date:EXACT`: get results from a given date
* `date:>=START`: get results after the given date (inclusive)
* `date:<=END`: get results before the given date (inclusive)
* `date:START..END`: get results between the start and end date

### Login

1. Open **Sources**, click **Options** next to Pixiv, and select **Login**.
2. Click **Sign in with Pixiv**. Complete the login and any verification prompts in Grabber's browser.
3. When the browser closes and Grabber shows **Success!**, click **Confirm**.

Grabber saves the access and refresh tokens for future searches. You can close the browser to cancel or sign in again to switch accounts.

The sign-in button requires a desktop build with Qt WebEngine. If the button is missing, choose **OAuth 2 (refresh token)**, enter your refresh token, and click **Test**.
