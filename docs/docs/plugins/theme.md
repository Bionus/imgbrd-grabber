---
title: Themes
---


## Themes

You can add Qt themes to Grabber, using [CSS](https://en.wikipedia.org/wiki/CSS) to customize all parts of the UI.

To add a new theme to Grabber, just create a folder in the `themes` directory (located in your [configuration directory](../configuration-files.md#location)) with the name of your theme. Then create a `style.css` file inside that new folder. You just have to write your CSS into that file!

The documentation for Qt's stylesheet can be found here:  
<https://doc.qt.io/qt-5/stylesheet-reference.html>

### System accent color

A theme can use the accent color of the system, like the built-in "Light" and "Dark" themes. To do so, list the accent colors of your theme in a comment of your `style.css` file, from the closest to the background color to the furthest:

```css
/* @accent-colors #26486B #346792 #1A72BB */
```

Grabber replaces these colors by shades of the system accent color, in the stylesheet and in the images of one of these colors. Each shade keeps the luminance of the color it replaces, so that texts stay as readable. If the accent color is grey or muted, the shades are too, and borders and images get more contrast to stay visible.

If you made a nice theme that you feel could be added to the default Grabber installation, feel free to propose it to the team by making a pull request!