function startWeatherTile() {
    var runtime = window.widget;
    var tile = document.getElementById("tile");
    var displayed = document.getElementById("placeholder");
    var openButton = document.getElementById("openWeather");
    var path = "file:///C:/Data/Weather/weather-tile.png";
    var request = 0;

    function loadTile() {
        var id = ++request;
        var image = new Image();
        image.alt = "Forecast from Weather";
        image.onload = function () {
            if (id !== request) return;
            tile.replaceChild(image, displayed);
            displayed = image;
        };
        image.onerror = function () {
            // Some file handlers reject query strings on local URLs.
            if (id !== request) return;
            image.onerror = null;
            image.src = path;
        };
        image.src = path + "?" + new Date().getTime() + "-" + id;
    }

    function resize() {
        var height = window.innerHeight || document.documentElement.clientHeight;
        document.body.className = height && height < 150 ? "mini" : "";
    }

    if (runtime && runtime.openApplication) {
        openButton.onclick = function () { runtime.openApplication(0xE1A57004, ""); };
        runtime.onshow = function () {
            resize();
            loadTile();
        };
    } else {
        openButton.style.display = "none";
    }
    window.onresize = resize;
    resize();
    loadTile();
    // The app rewrites the tile at most every 30 min, and onshow reloads it whenever
    // the home screen comes back: a 15 s reload kept the home screen busy decoding
    // and repainting the same picture.
    setInterval(loadTile, 10 * 60000);
}
