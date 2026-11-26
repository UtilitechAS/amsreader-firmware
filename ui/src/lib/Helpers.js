export function bcol(num) {
    return num === 1 ? 'green' : num === 2 ? 'yellow' : num === 3 ? 'red' : 'gray';
}

export function voltcol(volt, dark) {
    if(volt > 218 && volt < 242) return '#23ac05';
    if(volt > 212 && volt < 248) return '#b1d900';
    if(volt > 208 && volt < 252) return '#a3b200';
    return '#b20000';
};

export function ampcol(pct, dark) {
    let col;
    if(pct > 90) col = '#b20000';
    else if(pct > 85) col = '#b19601';
    else if(pct > 80) col = '#a3b200';
    else if(pct > 75) col = '#569f12';
    else col = '#23ac05';
    return col;
};

export function exportcol(pct) {
    if(pct > 75) return '#23ac05';
    else if(pct > 50) return '#77d900';
    else if(pct > 25) return '#94d900';
    else return '#569f12';
};

export function metertype(mt) {
    switch(mt) {
        case 1:
            return "Aidon";
        case 2:
            return "Kaifa";
        case 3:
            return "Kamstrup";
        case 8:
            return "Iskra";
        case 9:
            return "Landis+Gyr";
        case 10:
            return "Sagemcom";
        default:
            return "Unknown";
    }
}

export function zeropad(num) {
    num = num.toString();
    while (num.length < 2) num = "0" + num;
    return num;
}

export function boardtype(c, b) {
    switch(b) {
        case 5:
            switch(c) {
                case 'esp8266':
                    return "Pow-K (GPIO12)";
                case 'esp32s2':
                    return "Pow-K+";
            }
        case 7:
            switch(c) {
                case 'esp8266':
                    return "Pow-U (GPIO12)";
                case 'esp32s2':
                    return "Pow-U+";
            }
        case 6:
            return "Pow-P1";
        case 51:
            return "Wemos S2 mini";
        case 50:
            return "Generic ESP32-S2";
        case 201:
            return "Wemos LOLIN D32";
        case 202:
            return "Adafruit HUZZAH32";
        case 203:
            return "DevKitC";
        case 241:
            return "LilyGO T-ETH-POE";
        case 242:
            return "M5 PoESP32";
        case 243:
            return "WT32-ETH01";
        case 245:
            return "wESP32";
        case 200:
            return "Generic ESP32";
        case 2:
            return "HAN Reader 2.0 by Max Spencer";
        case 0:
            return "Custom hardware by Roar Fredriksen";
        case 1:
            return "Kamstrup module by Egil Opsahl";
        case 8:
            return "µHAN mosquito by dbeinder"
        case 3:
            return "Pow-K (UART0)";
        case 4:
            return "Pow-U (UART0)";
        case 101:
            return "Wemos D1 mini";
        case 100:
            return "Generic ESP8266";
        case 70:
            return "Generic ESP32-C3";
        case 71:
            return "ESP32-C3-DevKitM-1";
        case 80:
            return "Generic ESP32-S3";
    }
    return "Unknown";
}

export function isBusPowered(boardType) {
    switch(boardType) {
        case 2:
        case 4:
        case 7:
            return true;
    }
    return false;
}

export function uiVisibility(choice, state) {
    return choice == 1 || (choice == 2 && state);
}

export function wiki(page) {
    let ret = "https://wiki.amsleser.no";
    if(page) {
        ret += "/en/firmware#" + page;
    }
    return ret;
}

export function fmtnum(v,d) {
    if(v == null || isNaN(v)) return '-';
    if(isNaN(d))
        d = v < 1.0 ? 2 : v < 10.0 ? 1 : 0;
    return v.toFixed(d);
}

export function addHours(date, hours) {
    date.setTime(date.getTime() + hours * 3600000);
    return date;
}

export function addMinutes(date, minutes) {
    date.setTime(date.getTime() + minutes * 60000);
    return date;
}

export function getPriceSourceName(code) {
    if(code == "EOE") return "ENTSO-E";
    if(code == "HKS") return "hvakosterstrommen.no";
    if(code == "EDS") return "Energi Data Service";
    if(code == "MIX") return "Mixed sources";
    if(code == "FIX") return "Fixed price";
    return "Unknown (" + code + ")";
}

export function getPriceSourceUrl(code) {
    if(code == "EOE") return "https://transparency.entsoe.eu/";
    if(code == "HKS") return "https://www.hvakosterstrommen.no/";
    if(code == "EDS") return "https://www.energidataservice.dk/";
    if(code == "FIX") return "/priceconfig";
    return "#";
}

let tries = 0; 
export function scanForDevice(sysinfo, updateFn) {
    var url = "";
    tries++;

    var retry = function() {
        setTimeout(scanForDevice, 1000, sysinfo, updateFn);
    };

    if(sysinfo.net.ip && tries%3 == 0) {
        if(!sysinfo.net.ip) {
            retry();
            return;
        };
        url = "http://" + sysinfo.net.ip;
    } else if(sysinfo.hostname && tries%3 == 1) {
        url = "http://" + sysinfo.hostname;
    } else if(sysinfo.hostname && tries%3 == 2) {
        url = "http://" + sysinfo.hostname + ".local";
    } else {
        url = "";
    }
    if(console) console.log("Trying url " + url);
    if(updateFn) updateFn(url);
    
    var xhr = new XMLHttpRequest();
    xhr.timeout = 5000;
    xhr.addEventListener('abort', retry);
    xhr.addEventListener('error', retry);
    xhr.addEventListener('timeout', retry);
    xhr.addEventListener('load', function(e) {
        window.location.href = url ? url : "/";
    });
    xhr.open("GET", url + "/is-alive", true);
    xhr.send();
};

export function capitalize(s) {
    return s.charAt(0).toUpperCase() + s.slice(1);
}

export function getBaseChip(chip) {
    if(chip.startsWith("esp32")) return "esp32";
    return chip;
}

export function formatUnit(val, unit) {
    let ret = [val, unit];
    if(typeof val === 'undefined') {
        ret[0] = "-";
        ret[1] = unit;
    } else if(val >= 1_000_000_000) { // Over 1000 M
        ret[0] = (val / 1_000_000).toFixed(val > 10_000_000_000 ? 0 : 1);
        ret[1] = "M"+unit;
    } else if(val > 10_000) { // Over 10 k
        ret[0] = (val / 1000).toFixed(val > 1_000_000 ? 0 : val > 100_000 ? 1 : 2);
        ret[1] = "k"+unit;
    } else {
        ret[0] = val.toFixed(0);
        ret[1] = unit;
    }
    return ret;
}

export function formatCurrency(val, currency) {
    let ret = [fmtnum(val, 2), currency];
    if(typeof val === 'undefined') {
        ret[0] = "-";
        ret[1] = currency;
    } else if(Math.abs(val * 100) < 100) {
        ret[0] = fmtnum(val * 100.0, 2);
        switch(currency) {
            case 'NOK':
            case 'DKK':
                currency = 'øre';
                break;
            case 'SEK':
                currency = 'öre';
                break;
            case 'EUR':
                currency = 'cent';
                break;
            case 'CHF':
                currency = 'rp.';
                break;
            default:
                currency = currency+'/100';
        }
        ret[1] = currency;
    }
    return ret;
}

export let ipPattern = "((25[0-5]|(2[0-4]|1\\d|[1-9]|)\\d)\\.?\\b){4}";
export let asciiPattern = "[\\x20-\\x7E]+";
export let asciiPatternExt = "[\\x20-\\xFF]+";
// NetworkConfig.psk holds 63 characters; the device refuses a longer WiFi password
export let wifiPskPattern = "[\\x20-\\xFF]{1,63}";
export let charAndNumPattern = "[A-Za-z0-9_\\-]+";
// 32 hex digits, or the *** the device returns in place of a stored key
export let meterKeyPattern = "[0-9A-Fa-f]{32}|\\*{3}";
export let numPattern = "[0-9]+";


// Y axis with gridlines at round intervals (1, 2, 2.5 or 5 x 10^n), see #1313.
// lo/hi are the data extremes in display units (lo <= 0 <= hi), scale converts
// display units to the chart's value units. The step is the smallest one giving
// at most maxSteps intervals on the larger side of zero, so that side gets 4 to 7
// gridlines and the top gridline is at most one step above the highest value.
// All-zero data gives an axis from 0 to minSpan.
// Returns min/max in chart units and ticks from min to max inclusive.
export function niceAxis(lo, hi, scale = 1, maxSteps = 7, minSpan = 1) {
    let span = Math.max(hi, -lo);
    if(!(span > 0)) {
        span = minSpan;
        hi = minSpan;
    }
    let mag = Math.pow(10, Math.floor(Math.log10(span / maxSteps)));
    let step = mag;
    for(const f of [1, 2, 2.5, 5, 10]) {
        if(f == 2.5 && mag < 1) continue; // 0.25, 0.025 etc. give too wide labels
        step = f * mag;
        if(span / step <= maxSteps + 1e-9) break;
    }
    let up = Math.max(1, Math.ceil(hi / step - 1e-9));
    let down = lo < 0 ? Math.ceil(-lo / step - 1e-9) : 0;
    let decimals = 0;
    while(decimals < 6 && Math.abs(Math.round(step * Math.pow(10, decimals)) - step * Math.pow(10, decimals)) > 1e-6) decimals++;
    let ticks = [];
    for(let k = -down; k <= up; k++) {
        let v = k * step;
        ticks.push({ value: v * scale, label: v.toFixed(decimals) });
    }
    return { min: -down * step * scale, max: up * step * scale, ticks: ticks };
}
