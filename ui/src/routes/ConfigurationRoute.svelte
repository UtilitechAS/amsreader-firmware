<script>
    import { getConfiguration, configurationStore } from '../lib/ConfigurationStore'
    import { sysinfoStore, networksStore, dataStore } from '../lib/DataStores.js';
    import fetchWithTimeout from '../lib/fetchWithTimeout';
    import { translationsStore } from '../lib/TranslationService';
    import { wiki, ipPattern, asciiPattern, asciiPatternExt, charAndNumPattern, meterKeyPattern, numPattern, isBusPowered, wifiPskPattern } from '../lib/Helpers.js';
    import UartSelectOptions from '../lib/UartSelectOptions.svelte';
    import Mask from '../lib/Mask.svelte'
    import Badge from '../lib/Badge.svelte';
    import CountrySelectOptions from '../lib/CountrySelectOptions.svelte';
    import { push } from 'svelte-spa-router';
    import SubnetOptions from '../lib/SubnetOptions.svelte';
    import UiFeatureToggle from '../lib/UiFeatureToggle.svelte';
    import QrCode from 'svelte-qrcode';

    let basepath = "/";
    let sysinfo = {};
    let data;
  
    sysinfoStore.subscribe(v => sysinfo = v);
    dataStore.subscribe(v => data = v);

    let form;
    let translations = {};
    translationsStore.subscribe(update => {
      translations = update;
    });

    let uiElements = [{
        name: 'Import gauge',
        key: 'i'
    },{
        name: 'Export gauge',
        key: 'e'
    },{
        name: 'Voltage',
        key: 'v'
    },{
        name: 'Amperage',
        key: 'a'
    },{
        name: 'Per phase',
        key: 'h'
    },{
        name: 'Power factor',
        key: 'f'
    },{
        name: 'Reactive',
        key: 'r'
    },{
        name: 'Realtime',
        key: 'c'
    },{
        name: 'Peaks',
        key: 't'
    },{
        name: 'Realtime plot',
        key: 'l'
    },{
        name: 'Price',
        key: 'p'
    },{
        name: 'Day plot',
        key: 'd'
    },{
        name: 'Month plot',
        key: 'm'
    },{
        name: 'Temperature plot',
        key: 's'
    },{
        name: 'Dark mode',
        key: 'k'
    }];

    let loading = true;
    let saving = false;

    let cloudenabled = false;

    let configuration;
    let languages = [];
    configurationStore.subscribe(update => {
        if(update.version) {
            cloudenabled = update?.c?.e;
            configuration = update;
            loading = false;
            languages = [{ code: 'en', name: 'English'}];
            if(configuration?.u?.lang && configuration.u.lang != 'en') {
                languages.push({ code: configuration.u.lang, name: translations.language?.name ?? "Unknown"})
            }
            languages.push({ code: 'hub', name: 'Load from server'})
        }
    });
    getConfiguration();

    let manual = true;
    let networks = {};
    networksStore.subscribe(update => {
        manual = true;
        for (let i = 0; i < update.n.length; i++) {
            let net = update.n[i];
            if(net.s == configuration?.w?.s) {
                manual = false;
                break;
            }
        }
        networks = update;
    });

    let isFactoryReset = false;
    let isFactoryResetComplete = false;
    async function factoryReset() {
        if(confirm("Factory reset?")) {
            isFactoryReset = true;
            const data = new URLSearchParams();
            data.append("perform", "true");
            const response = await fetch('reset', {
                method: 'POST',
                body: data
            });
            let res = (await response.json());
            isFactoryReset = false;
            isFactoryResetComplete = res.success;
        }
    }

    async function handleSubmit(e) {
        saving = true;
		const formData = new FormData(e.target);
		const data = new URLSearchParams();
		for (let field of formData) {
			const [key, value] = field
			data.append(key, value)
		}

        const response = await fetch('save', {
            method: 'POST',
            body: data
        });
        let res = (await response.json())
        if(!res.success) {
            saving = false;
            alert((translations.conf?.save_failed ?? "The configuration was not saved") + (res.message ? ': ' + res.message : ''));
            return;
        }

        sysinfoStore.update(s => {
            s.hostname = formData.get('gh');
            s.usrcfg = res.success;
            s.booting = res.reboot;
            if(formData.get('nm') == 'static') {
                s.net.ip = formData.get('ni');
                s.net.mask = formData.get('nu');
                s.net.gw = formData.get('ng');
                s.net.dns1 = formData.get('nd');
            }
            s.ui = configuration.u;
            return s;
        });

        saving = false;
        push(basepath);
	}

    async function reboot() {
      const response = await fetch('reboot', {
            method: 'POST'
        });
        let res = (await response.json())
    }

    const askReboot = function() {
      if(confirm('Reboot?')) {
        sysinfoStore.update(s => {
            s.booting = true;
            return s;
        });
        reboot();
      }
    }

    async function askDeleteCa() {
        if(confirm('Are you sure you want to delete CA?')) {
            const response = await fetch('mqtt-ca', {
                method: 'POST'
            });
            let res = (await response.text())
            configurationStore.update(c => {
                c.q.s.c = false;
                return c;
            });
        }
    }

    async function askDeleteCert() {
        if(confirm('Are you sure you want to delete cert?')) {
            const response = await fetch('mqtt-cert', {
                method: 'POST'
            });
            let res = (await response.text())
            configurationStore.update(c => {
                c.q.s.r = false;
                return c;
            });
        }
    }

    async function askDeleteKey() {
        if(confirm('Are you sure you want to delete key?')) {
            const response = await fetch('mqtt-key', {
                method: 'POST'
            });
            let res = (await response.text())
            configurationStore.update(c => {
                c.q.s.k = false;
                return c;
            });
        }
    }

    const updateMqttPort = function() {
        if(configuration.q.s.e) {
            if(configuration.q.p == 1883) configuration.q.p = 8883;
        } else {
            if(configuration.q.p == 8883) configuration.q.p = 1883;
        }
    }

    async function languageChanged() {
        if(configuration.u.lang == 'hub') {
            const response = await fetchWithTimeout("http://hub.amsleser.no/hub/language/list.json");
            languages = (await response.json())
            configuration.u.lang = translations.language.code;
        }
    }

    async function enablePriceFetch() {
        configuration.p.e = true;
    }

    let gpioMax = 44;
    $: {
        gpioMax = sysinfo.chip == 'esp8266' ? 16 : sysinfo.chip == 'esp32s2' ? 44 : 39;
    }

    async function cloudBind() {
        const response = await fetchWithTimeout("cloudkey.json");
        if(response.status == 200) {
            let data = await response.json();
            window.open("https://www.amsleser.cloud/device/" + data.seed);
        } else {
            alert("Not able to bind to cloud");
        }
    }

    const _global = (window || global);
    _global.bindToCloud = function() {
        console.log("BIND CALLED");
    }

    async function toggleShowWifiPass() {
        const input = form.querySelector('input[name="wp"]');
        toggleShowPass.call(this, input);
    }

    async function toggleShowMqttPass() {
        const input = form.querySelector('input[name="qa"]');
        toggleShowPass.call(this, input);
    }

    async function toggleShowWebPass() {
        const input = form.querySelector('input[name="gp"]');
        toggleShowPass.call(this, input);
    }

    async function toggleShowPass(input) {
        if(input.type === 'password') {
            input.type = 'text';
            this.textContent = '🙈';
        } else {
            input.type = 'password';
            this.textContent = '👁️';
        }
    }
</script>

<form bind:this={form} on:submit|preventDefault={handleSubmit} autocomplete="off">
    <div class="grid xl:grid-cols-4 lg:grid-cols-2 md:grid-cols-2">
        {#if configuration?.g}
        <div class="cnt">
            <strong class="text-sm">{translations.conf?.general?.title ?? "General"}</strong>
            <a href="{wiki('general')}" target="_blank" class="float-right">&#9432;</a>
            <input type="hidden" name="g" value="true"/>
            <div class="my-1">
                <div class="flex">
                    <div>
                        {translations.conf?.general?.hostname ?? "Hostname"}<br/>
                        <input name="gh" bind:value={configuration.g.h} type="text" class="in-f w-full" pattern={charAndNumPattern}/>
                    </div>
                    <div>
                        {translations.conf?.general?.timezone ?? "Time zone"}<br/>
                        <select name="gt" bind:value={configuration.g.t} class="in-l w-full">
                            <CountrySelectOptions/>
                        </select>
                    </div>
                </div>
            </div>
            <input type="hidden" name="p" value="true"/>
            <div class="my-1">
                <div class="flex">
                    <div class="w-full">
                        {translations.conf?.price?.region ?? "Price region"}<br/>
                        <select name="pr" bind:value={configuration.p.r} on:change={enablePriceFetch} class="in-f w-full">
                            <optgroup label="Norway">
                                {#if !configuration.p.t}
                                    <option value="NO1S">NO1 w/support</option>
                                    <option value="NO2S">NO2 w/support</option>
                                    <option value="NO3S">NO3 w/support</option>
                                    <option value="NO4S">NO4 w/support</option>
                                    <option value="NO5S">NO5 w/support</option>
                                {/if}
                                <option value="10YNO-1--------2">NO1</option>
                                <option value="10YNO-2--------T">NO2</option>
                                <option value="10YNO-3--------J">NO3</option>
                                <option value="10YNO-4--------9">NO4</option>
                                <option value="10Y1001A1001A48H">NO5</option>
                            </optgroup>
                            <optgroup label="Sweden">
                                <option value="10Y1001A1001A44P">SE1</option>
                                <option value="10Y1001A1001A45N">SE2</option>
                                <option value="10Y1001A1001A46L">SE3</option>
                                <option value="10Y1001A1001A47J">SE4</option>
                                </optgroup>
                            <optgroup label="Denmark">
                                <option value="10YDK-1--------W">DK1</option>
                                <option value="10YDK-2--------M">DK2</option>
                            </optgroup>
                            <optgroup label="Italy">
                                <option value="10Y1001A1001A73I">IT North</option>
                                <option value="10Y1001A1001A70O">IT Centre-North</option>
                                <option value="10Y1001A1001A71M">IT Centre-South</option>
                                <option value="10Y1001A1001A788">IT South</option>
                                <option value="10Y1001C--00096J">IT Calabria</option>
                                <option value="10Y1001A1001A75E">IT Sicily</option>
                                <option value="10Y1001A1001A74G">IT Sardinia</option>
                            </optgroup>
                            <option value="10YAL-KESH-----5">Albania</option>
                            <option value="10YAT-APG------L">Austria</option>
                            <option value="10YBE----------2">Belgium</option>
                            <option value="10YCA-BULGARIA-R">Bulgaria</option>
                            <option value="10YHR-HEP------M">Croatia</option>
                            <option value="10YCZ-CEPS-----N">Czech Republic</option>
                            <option value="10Y1001A1001A39I">Estonia</option>
                            <option value="10YFI-1--------U">Finland</option>
                            <option value="10YFR-RTE------C">France</option>
                            <option value="10Y1001A1001A82H">Germany / Luxembourg</option>
                            <option value="10YGR-HTSO-----Y">Greece</option>
                            <option value="10YHU-MAVIR----U">Hungary</option>
                            <option value="10Y1001A1001A59C">Ireland</option>
                            <option value="10Y1001C--00100H">Kosovo</option>
                            <option value="10YLV-1001A00074">Latvia</option>
                            <option value="10YLT-1001A0008Q">Lithuania</option>
                            <option value="10YCS-CG-TSO---S">Montenegro</option>
                            <option value="10YNL----------L">Netherlands</option>
                            <option value="10YMK-MEPSO----8">North Macedonia</option>
                            <option value="10YPL-AREA-----S">Poland</option>
                            <option value="10YPT-REN------W">Portugal</option>
                            <option value="10YRO-TEL------P">Romania</option>
                            <option value="10YCS-SERBIATSOV">Serbia</option>
                            <option value="10YSK-SEPS-----K">Slovakia</option>
                            <option value="10YSI-ELES-----O">Slovenia</option>
                            <option value="10YES-REE------0">Spain</option>
                            <option value="10YCH-SWISSGRIDZ">Switzerland</option>
                        </select>
                    </div>
                    <div>
                        {translations.conf?.price?.resolution ?? "Resolution"}<br/>
                        <select name="pm" bind:value={configuration.p.m} class="in-m">
                            {#each [15,60] as m}
                            <option value={m}>{m}M</option>
                            {/each}
                        </select>
                    </div>
                    <div>
                        {translations.conf?.price?.currency ?? "Currency"}<br/>
                        <select name="pc" bind:value={configuration.p.c} class="in-l">
                            {#each ["NOK","SEK","DKK","EUR","CHF"] as c}
                            <option value={c}>{c}</option>
                            {/each}
                        </select>
                    </div>
                </div>
            </div>
            <div class="my-1">
                <a href="#/priceconfig" class="text-blue-600 hover:text-blue-800">{translations.conf?.price?.conf ?? "Configure"}</a>
            </div>
            <div class="my-1">
                <label><input type="checkbox" name="pe" value="true" bind:checked={configuration.p.e} class="rounded mb-1"/> {translations.conf?.price?.enabled ?? "Enabled"}</label>
                {#if configuration.p.e && sysinfo.chip != 'esp8266'}
                <input name="pt" type="hidden" bind:value={configuration.p.t}/>
                <br/><input type="password" class="in-s" maxlength="36" autocomplete="new-password" placeholder="ENTSO-E API key" bind:value={configuration.p.t}/>
                {/if}
            </div>
            <div class="my-1">
                {translations.conf?.general?.security?.title ?? "Security"}<br/>
                <select name="gs" bind:value={configuration.g.s} class="in-s">
                    <option value={0}>{translations.conf?.general?.security?.none ?? "None"}</option>
                    <option value={1}>{translations.conf?.general?.security?.conf ?? "Conf"}</option>
                    <option value={2}>{translations.conf?.general?.security?.all ?? "All"}</option>
                </select>
            </div>
            {#if configuration.g.s > 0}
            <div class="my-1">
                {translations.conf?.general?.security?.username ?? "Username"}<br/>
                <input name="gu" bind:value={configuration.g.u} type="text" class="in-s" maxlength="36" pattern={asciiPattern}/>
            </div>
            <div class="my-1">
                {translations.conf?.general?.security?.password ?? "Password"}<br/>
                <div class="flex">
                    <input name="gp" bind:value={configuration.g.p} type="password" class="in-f w-full" maxlength="36" pattern={asciiPattern}/>
                    <span on:click={toggleShowWebPass} class="in-post link">👁️</span>
                </div>
            </div>
            {/if}
            <div class="my-1">
                {translations.conf?.general?.context ?? "Context"}<br/>
                <input name="gc" bind:value={configuration.g.c} type="text" pattern={charAndNumPattern} placeholder={translations.conf?.general?.context_placeholder ?? "/"} class="in-s" maxlength="36"/>
            </div>
        </div>
        {/if}
        {#if configuration?.m}
        <div class="cnt">
            <strong class="text-sm">{translations.conf?.meter?.title ?? "Meter"}</strong>
            <a href="{wiki('meter')}" target="_blank" class="float-right">&#9432;</a>
            <input type="hidden" name="m" value="true"/>
            <input type="hidden" name="mo" value="1"/>
            <div class="my-1">
                {translations.conf?.meter?.comm?.title ?? "Communication"}<br/>
                <select name="ma" bind:value={configuration.m.a} class="in-s">
                    <option value={0}>{translations.conf?.meter?.comm?.passive ?? "Passive"}</option>
                    <option value={2}>{translations.conf?.meter?.comm?.pulse ?? "Pulse"}</option>
                    {#if sysinfo?.features?.includes('kmp')}
                    <option value={9}>KMP</option>
                    {/if}
                </select>
            </div>
            {#if configuration.m.a === 2}
                <div class="my-1">
                    <span>{translations.conf?.meter?.pulses ?? "Pulses per kWh"}</span>
                    <input name="mb" bind:value={configuration.m.b} class="in-s tr" type="number" min={1} max={3600}/>
                </div>
            {:else}
                <div class="my-1">
                    <span class="float-right">{translations.conf?.meter?.buffer ?? "Buffer size"}</span>
                    <span>{translations.conf?.meter?.serial ?? "Serial conf."}</span>
                    <label class="mt-2 ml-3 whitespace-nowrap"><input name="mi" value="true" bind:checked={configuration.m.i} type="checkbox" class="rounded mb-1"/> {translations.conf?.meter?.inverted ?? "inverted"}</label>
                    <div class="flex w-full">
                        <select name="mb" bind:value={configuration.m.b} class="in-f tr w-1/2">
                            <option value={0} disabled={configuration.m.b != 0}>Autodetect</option>
                            {#each [3,12,24,48,96,192,384,576,1152] as b}
                            <option value={b*100}>{b*100}</option>
                            {/each}
                        </select>
                        <select name="mp" bind:value={configuration.m.p} class="in-m" disabled={configuration.m.b == 0}>
                            <option value={0} disabled={configuration.m.b != 0}>-</option>
                            <option value={2}>7N1</option>
                            <option value={3}>8N1</option>
                            <option value={7}>8N2</option>
                            <option value={10}>7E1</option>
                            <option value={11}>8E1</option>
                        </select>
                        <input name="ms" type="number" bind:value={configuration.m.s} min={64} max={sysinfo.chip == 'esp8266' ? configuration.i.h.p == 3 || configuration.i.h.p == 113 ? 512 : 256 : 4096} step={64} class="in-l tr w-1/2">
                    </div>
                </div>
            {/if}
            <div class="my-1">
                {translations.common?.voltage ?? "Voltage"}<br/>
                <select name="md" bind:value={configuration.m.d} class="in-s">
                    <option value={2}>400V (TN)</option>
                    <option value={1}>230V (IT/TT)</option>
                </select>
            </div>
            <div class="my-1 flex">
                <div class="mx-1">
                    {translations.conf?.meter?.fuse ?? "Main fuse"}<br/>
                    <label class="flex">
                        <input name="mf" bind:value={configuration.m.f} type="number" min="5" max="65535" class="in-f tr w-full"/>
                        <span class="in-post">A</span>
                    </label>
                </div>
                <div class="mx-1">
                    {translations.conf?.meter?.prod ?? "Production"}<br/>
                    <label class="flex">
                        <input name="mr" bind:value={configuration.m.r} type="number" min="0" max="65535" class="in-f tr w-full"/>
                        <span class="in-post">kWp</span>
                    </label>
                </div>
            </div>
            <div class="my-1">
            </div>
            
            <div class="my-1">
                <label><input type="checkbox" name="me" value="true" bind:checked={configuration.m.e.e} class="rounded mb-1"/> {translations.conf?.meter?.encrypted ?? "Encrypted"}</label>
                {#if configuration.m.e.e}
                <br/><input name="mek" bind:value={configuration.m.e.k} type="text" class="in-s" pattern={meterKeyPattern}/>
                {/if}
            </div>
            {#if configuration.m.e.e}
            <div class="my-1">
                {translations.conf?.meter?.authkey ?? "Authentication key"}<br/>
                <input name="mea" bind:value={configuration.m.e.a} type="text" class="in-s" pattern={meterKeyPattern}/>
            </div>
            {/if}

            <label><input type="checkbox" name="mm" value="true" bind:checked={configuration.m.m.e} class="rounded mb-1"/> {translations.conf?.meter?.multipliers?.title ?? "Multipliers"}</label>
            {#if configuration.m.m.e}
            <div class="flex my-1">
                <div class="w-1/4">
                    {translations.conf?.meter?.multipliers?.watt ?? "Watt"}<br/>
                    <input name="mmw" bind:value={configuration.m.m.w} type="number" min="0.00" max="1000" step="0.001" class="in-f tr w-full"/>
                </div>
                <div class="w-1/4">
                    {translations.conf?.meter?.multipliers?.volt ?? "Volt"}<br/>
                    <input name="mmv" bind:value={configuration.m.m.v} type="number" min="0.00" max="1000" step="0.001" class="in-m tr w-full"/>
                </div>
                <div class="w-1/4">
                    {translations.conf?.meter?.multipliers?.amp ?? "Amp"}<br/>
                    <input name="mma" bind:value={configuration.m.m.a} type="number" min="0.00" max="1000" step="0.001" class="in-m tr w-full"/>
                </div>
                <div class="w-1/4">
                    {translations.conf?.meter?.multipliers?.kwh ?? "kWh"}<br/>
                    <input name="mmc" bind:value={configuration.m.m.c} type="number" min="0.00" max="1000" step="0.001" class="in-l tr w-full"/>
                </div>
            </div>
            {/if}
        </div>
        {/if}
        {#if configuration?.w}
        <div class="cnt">
            <strong class="text-sm">{translations.conf?.connection?.title ?? "Connection"}</strong>
            <a href="{wiki('connection')}" target="_blank" class="float-right">&#9432;</a>
            <input type="hidden" name="w" value="true"/>
            <div class="my-1">
                <select name="nc" class="in-s" bind:value={configuration.n.c}>
                    <option value={1}>{translations.conf?.connection?.wifi ?? "WiFi"}</option>
                    <option value={2} disabled={configuration?.wg?.e}>{translations.conf?.connection?.ap ?? "AP"}</option>
                    {#if sysinfo.if && sysinfo.if.eth}
                    <option value={3} disabled={configuration?.wg?.e}>{translations.conf?.connection?.eth ?? "Ethernet"}</option>
                    {/if}
                </select>
            </div>
            {#if configuration.n.c == 1 || configuration.n.c == 2}
                <div class="my-1">
                    {translations.conf?.connection?.ssid ?? "SSID"}
                    <label class="float-right mr-3"><input type="checkbox" value="true" bind:checked={manual} class="rounded mb-1"/> manual</label>
                    <br/>
                    {#if manual}
                        <input name="ws" bind:value={configuration.w.s} type="text" class="in-s" pattern={asciiPatternExt} required={configuration.n.c == 1 || configuration.n.c == 2}/>
                    {:else}
                        <select name="ws" bind:value={configuration.w.s} class="in-s" required={configuration.n.c == 1 || configuration.n.c == 2}>
                            {#if networks?.c == -1}
                                <option value="" selected disabled>Scanning...</option>
                            {/if}
                            {#if networks?.n}
                                {#each networks?.n as network}
                                    <option value={network.s}>{network.s} ({network.e}, RSSI: {network.r})</option>
                                {/each}
                            {/if}
                        </select>
                    {/if}
                </div>
                <div class="my-1">
                    {translations.conf?.connection?.psk ?? "Password"}<br/>
                    <div class="flex">
                        <input name="wp" bind:value={configuration.w.p} type="password" class="in-f w-full" pattern={wifiPskPattern} title={translations.conf?.connection?.psk_max ?? "Maximum 63 characters"} required={configuration.n.c == 2} minlength={configuration.n.c == 2 ? 8 : null}/>
                        <span on:click={toggleShowWifiPass} class="in-post link">👁️</span>
                    </div>
                </div>
                <div class="my-1 flex">
                    <div class="w-1/2">
                        {translations.conf?.connection?.ps?.title ?? "Power saving"}<br/>
                        <select name="wz" bind:value={configuration.w.z} class="in-s">
                            <option value={255}>{translations.conf?.connection?.ps?.default ?? "Default"}</option>
                            <option value={0}>{translations.conf?.connection?.ps?.off ?? "Off"}</option>
                            <option value={1}>{translations.conf?.connection?.ps?.min ?? "Min"}</option>
                            <option value={2}>{translations.conf?.connection?.ps?.max ?? "Max"}</option>
                        </select>
                    </div>
                    <div class="ml-2 w-1/2">
                        {translations.conf?.connection?.pwr ?? "Power"}<br/>
                        <div class="flex">
                            <input name="ww" bind:value={configuration.w.w} type="number" min="0" max="20.5" step="0.5" class="in-f tr w-full"/>
                            <span class="in-post">dBm</span>
                        </div>
                    </div>
                </div>
                <div class="my-3">
                    <label><input type="checkbox" name="wb" value="true" bind:checked={configuration.w.b} class="rounded mb-1"/> {translations.conf?.connection?.tick_11b ?? "802.11b"}</label>
                </div>
            {/if}
        </div>
        {/if}
        {#if configuration?.wg && configuration.n.c == 1}
        <div class="cnt">
            <strong class="text-sm">{translations.conf?.wireguard?.title ?? "WireGuard VPN"}</strong>
            <input type="hidden" name="wg" value="true"/>
            <div class="my-1">
                <label><input type="checkbox" name="wge" value="true" bind:checked={configuration.wg.e} class="rounded mb-1"/> {translations.conf?.wireguard?.enabled ?? "Enable full-tunnel VPN"}</label>
            </div>
            <div class="my-1">
                {translations.conf?.wireguard?.address ?? "Tunnel IPv4 address"}<br/>
                <input name="wga" bind:value={configuration.wg.a} type="text" class="in-s" pattern={ipPattern} required={configuration.wg.e}/>
            </div>
            <div class="my-1">
                {translations.conf?.wireguard?.private_key ?? "Device private key"}<br/>
                <input name="wgk" bind:value={configuration.wg.k} type="password" class="in-s" maxlength="44" required={configuration.wg.e}/>
            </div>
            <div class="my-1">
                {translations.conf?.wireguard?.peer_public_key ?? "Peer public key"}<br/>
                <input name="wgp" bind:value={configuration.wg.p} type="password" class="in-s" maxlength="44" required={configuration.wg.e}/>
            </div>
            <div class="my-1">
                {translations.conf?.wireguard?.endpoint ?? "Peer endpoint host"}<br/>
                <input name="wgh" bind:value={configuration.wg.h} type="text" class="in-s" maxlength="63" pattern="[A-Za-z0-9.-]+" required={configuration.wg.e}/>
            </div>
            <div class="my-1">
                {translations.conf?.wireguard?.port ?? "Peer endpoint port"}<br/>
                <input name="wgo" bind:value={configuration.wg.o} type="number" min="1" max="65535" class="in-s" required={configuration.wg.e}/>
            </div>
            <small>{translations.conf?.wireguard?.note ?? "Routes application traffic through WireGuard. Application services stay offline until the tunnel route is active; Wi-Fi DNS/NTP is needed to establish the tunnel."}</small>
        </div>
        {/if}
        {#if configuration?.n}
        <div class="cnt">
            <strong class="text-sm">{translations.conf?.network?.title ?? "Network"}</strong>
            <a href="{wiki('network')}" target="_blank" class="float-right">&#9432;</a>
            <div class="my-1">
                {translations.conf?.network?.ip ?? "IP"}<br/>
                <div class="flex">
                    <select name="nm" bind:value={configuration.n.m} class="in-f">
                        <option value="dhcp">{translations.conf?.network?.dhcp ?? "DHCP"}</option>
                        <option value="static">{translations.conf?.network?.static ?? "Static"}</option>
                    </select>
                    <input name="ni" bind:value={configuration.n.i} type="text" class="in-m w-full" disabled={configuration.n.m == 'dhcp'} required={configuration.n.m == 'static'} pattern={ipPattern}/>
                    <select name="ns" bind:value={configuration.n.s} class="in-l" disabled={configuration.n.m == 'dhcp'} required={configuration.n.m == 'static'}>
                        <SubnetOptions/>
                    </select>
                </div>
            </div>
            {#if configuration.n.m == 'static'}
            <div class="my-1">
                {translations.conf?.network?.gw ?? "Gateway"}<br/>
                <input name="ng" bind:value={configuration.n.g} type="text" class="in-s" pattern={ipPattern}/>
            </div>
            <div class="my-1">
                {translations.conf?.network?.dns ?? "DNS"}<br/>
                <div class="flex">
                    <input name="nd1" bind:value={configuration.n.d1} type="text" class="in-f w-full" pattern={ipPattern}/>
                    <input name="nd2" bind:value={configuration.n.d2} type="text" class="in-l w-full" pattern={ipPattern}/>
                </div>
            </div>
            {/if}
            <div class="my-1">
                <label><input name="nx" value="true" bind:checked={configuration.n.x} type="checkbox" class="rounded mb-1"/> IPv6</label>
            </div>
            <div class="my-1">
                <label><input name="nd" value="true" bind:checked={configuration.n.d} type="checkbox" class="rounded mb-1"/> {translations.conf?.network?.tick_mdns ?? "mDNS"}</label>
            </div>
            <input type="hidden" name="ntp" value="true"/>
            <div class="my-1">
                {translations.conf?.network?.ntp ?? "NTP"}<br/>
                <div class="flex">
                    <input name="ntph" bind:value={configuration.n.n1} type="text" class="in-s" pattern={asciiPattern}/>
                </div>
            </div>
        </div>
        {/if}
        {#if configuration?.q}
        <div class="cnt">
            <strong class="text-sm">{translations.conf?.mqtt?.title ?? "MQTT"}</strong>
            <a href="{wiki('mqtt')}" target="_blank" class="float-right">&#9432;</a>
            <input type="hidden" name="q" value="true"/>
            <div class="my-1">
                {translations.conf?.mqtt?.server ?? "Server"}
                {#if sysinfo.chip != 'esp8266'}
                <label class="float-right mr-3"><input type="checkbox" name="qs" value="true" bind:checked={configuration.q.s.e} class="rounded mb-1" on:change={updateMqttPort}/> SSL</label>
                {/if}
                <br/>
                <div class="flex">
                    <input name="qh" bind:value={configuration.q.h} type="text" class="in-f w-2/3" pattern={asciiPattern}/>
                    <input name="qp" bind:value={configuration.q.p} type="number" min="1024" max="65535" class="in-l tr w-1/3"/>
                </div>
            </div>
            {#if configuration.q.s.e}
            <div class="my-1 flex">
                <span class="flex pr-2">
                    {#if configuration.q.s.c}
                    <span class="bd-on"><a href="#/mqtt-ca">{translations.conf?.mqtt?.ca_ok ?? "CA OK"}</a></span>
                    <span class="bd-off"  on:click={askDeleteCa} on:keypress={askDeleteCa}>&#128465;</span>
                    {:else}
                    <a href="#/mqtt-ca"><Badge color="blue" text={translations.conf?.mqtt?.btn_ca_upload ?? "Upload CA"} title={translations.conf?.mqtt?.title_ca ?? ""}/></a>
                    {/if}
                </span>

                <span class="flex pr-2">
                    {#if configuration.q.s.r}
                    <span class="bd-on"><a href="#/mqtt-cert">{translations.conf?.mqtt?.crt_ok ?? "Cert OK"}</a></span>
                    <span class="bd-off" on:click={askDeleteCert} on:keypress={askDeleteCert}>&#128465;</span>
                    {:else}
                    <a href="#/mqtt-cert"><Badge color="blue" text={translations.conf?.mqtt?.btn_crt_upload ?? "Upload cert"} title={translations.conf?.mqtt?.title_crt ?? ""}/></a>
                    {/if}
                </span>

                <span class="flex pr-2">
                    {#if configuration.q.s.k}
                    <span class="bd-on"><a href="#/mqtt-key">{translations.conf?.mqtt?.key_ok ?? "Key OK"}</a></span>
                    <span class="bd-off" on:click={askDeleteKey} on:keypress={askDeleteKey}>&#128465;</span>
                    {:else}
                    <a href="#/mqtt-key"><Badge color="blue" text={translations.conf?.mqtt?.btn_key_upload ?? "Upload key"} title={translations.conf?.mqtt?.title_key ?? ""}/></a>
                    {/if}
                </span>
            </div>
            {#if !configuration.q.s.c}
            <div class="my-1">
                <div class="bd-yellow">{translations.conf?.mqtt?.no_ca ?? "No CA uploaded: the server's identity is not verified"}</div>
            </div>
            {/if}
            {/if}
            <div class="my-1">
                {translations.conf?.mqtt?.user ?? "Username"}<br/>
                <input name="qu" bind:value={configuration.q.u} type="text" class="in-s" pattern={asciiPatternExt}/>
            </div>
            <div class="my-1">
                {translations.conf?.mqtt?.pass ?? "Password"}<br/>
                <div class="flex">
                    <input name="qa" bind:value={configuration.q.a} type="password" class="in-f w-full" pattern={asciiPatternExt}/>
                    <span on:click={toggleShowMqttPass} class="in-post link">👁️</span>
                </div>
            </div>
            <div class="my-1 flex">
                <div>
                    {translations.conf?.mqtt?.id ?? "Client ID"}<br/>
                    <input name="qc" bind:value={configuration.q.c} type="text" class="in-f w-full" required={configuration.q.h} pattern={charAndNumPattern}/>
                </div>
                <div>
                    {translations.conf?.mqtt?.payload ?? "Payload"}<br/>
                    <select name="qm" bind:value={configuration.q.m} class="in-l">
                        <option value={1}>Raw (minimal)</option>
                        <option value={2}>Raw (full)</option>
                        <option value={3}>Domoticz</option>
                        <option value={4}>Home-Assistant</option>
                        <option value={0}>JSON (classic)</option>
                        <option value={5}>JSON (multi topic)</option>
                        <option value={6}>JSON (flat)</option>
                        <option value={255}>HEX dump</option>
                    </select>
                </div>
            </div>
            <div class="my-1">
                {translations.conf?.mqtt?.publish ?? "Publish topic"}<br/>
                <input name="qb" bind:value={configuration.q.b} type="text" class="in-s" pattern={asciiPattern}/>
            </div>
            <div class="my-1">
                {translations.conf?.mqtt?.subscribe ?? "Subscribe topic"}<br/>
                <input name="qr" bind:value={configuration.q.r} type="text" class="in-s" pattern={asciiPattern} placeholder="{configuration.q.b}/command"/>
            </div>
            <div class="my-1">
                {translations.conf?.mqtt?.update ?? "Update method"}
                <span class="float-right">{translations.conf?.mqtt?.interval ?? "Interval"}</span>
                <div class="flex">
                    <select name="qt" bind:value={configuration.q.t} class="in-f w-1/2">
                        <option value={0}>{translations.conf?.mqtt?.realtime ?? "Real time"}</option>
                        <option value={1}>{translations.conf?.mqtt?.interval ?? "Interval"}</option>
                    </select>
                    <input name="qd" bind:value={configuration.q.d} type="number" min="1" max="3600" class="in-l tr w-1/2" disabled={configuration?.q?.t != 1}/>
                </div>
            </div>
            <div class="my-1">
                <div class="grid grid-cols-3">
                    <p>{translations.conf?.mqtt?.timeout ?? "Timeout"}</p>
                    <p>{translations.conf?.mqtt?.keepalive ?? "Keep-alive"}</p>
                    <p>{translations.conf?.mqtt?.autoreboot ?? "Auto-reboot"}</p>
                </div>
                <div class="flex">
                    <input name="qi" bind:value={configuration.q.i} type="number" min="500" max="10000" class="in-f tr w-1/2"/>
                    <input name="qk" bind:value={configuration.q.k} type="number" min="5" max="180" class="in-m tr w-1/2"/>
                    <input name="qe" bind:value={configuration.q.e} type="number" min="0" max="240" class="in-l tr w-1/2"/>
                </div>
            </div>
            <div class="my-1">
                <label><input type="checkbox" name="qdc" value="true" bind:checked={configuration.q.dc} class="rounded mb-1"/> {translations.conf?.mqtt?.allowdestructive ?? "Allow destructive commands"}</label>
            </div>
        </div>
        {/if}
        {#if configuration?.q?.m == 3}
            <div class="cnt">
                <strong class="text-sm">{translations.conf?.mqtt?.domoticz?.title ?? "Domoticz"}</strong>
                <a href="{wiki('MQTT-configuration#domoticz')}" target="_blank" class="float-right">&#9432;</a>
                <input type="hidden" name="o" value="true"/>
                <div class="my-1 flex">
                    <div class="w-1/2">
                        {translations.conf?.mqtt?.domoticz?.eidx ?? "Electricity IDX"}<br/>
                        <input name="oe" bind:value={configuration.o.e} type="text" class="in-f tr w-full" pattern={numPattern}/>
                    </div>
                    <div class="w-1/2">
                        {translations.conf?.mqtt?.domoticz?.cidx ?? "Current IDX"}<br/>
                        <input name="oc" bind:value={configuration.o.c} type="text" class="in-l tr w-full" pattern={numPattern}/>
                    </div>
                </div>
                <div class="my-1">
                    {translations.conf?.mqtt?.domoticz?.vidx ?? "Voltage IDX"}: L1, L2 & L3
                    <div class="flex">
                        <input name="ou1" bind:value={configuration.o.u1} type="text" class="in-f tr w-1/3" pattern={numPattern}/>
                        <input name="ou2" bind:value={configuration.o.u2} type="text" class="in-m tr w-1/3" pattern={numPattern}/>
                        <input name="ou3" bind:value={configuration.o.u3} type="text" class="in-l tr w-1/3" pattern={numPattern}/>
                    </div>
                </div>
            </div>
        {/if}
        {#if configuration?.q?.m == 4}
            <div class="cnt">
                <strong class="text-sm">{translations.conf?.mqtt?.ha?.title ?? "Home-Assistant"}</strong>
                <a href="{wiki('MQTT-configuration#home-assistant')}" target="_blank" class="float-right">&#9432;</a>
                <input type="hidden" name="h" value="true"/>
                <div class="my-1">
                    {translations.conf?.mqtt?.ha?.discovery ?? "Discovery topic prefix"}<br/>
                    <input name="ht" bind:value={configuration.h.t} type="text" class="in-s" placeholder="homeassistant" pattern={asciiPattern}/>
                </div>
                <div class="my-1">
                    {translations.conf?.mqtt?.ha?.hostname ?? "Hostname for URL"}<br/>
                    <input name="hh" bind:value={configuration.h.h} type="text" class="in-s" placeholder="{configuration.g.h}.local" pattern={asciiPattern}/>
                </div>
                <div class="my-1">
                    {translations.conf?.mqtt?.ha?.tag ?? "Name tag"}<br/>
                    <input name="hn" bind:value={configuration.h.n} type="text" class="in-s" pattern={asciiPattern}/>
                </div>
            </div>
        {/if}
        {#if configuration?.c}
            <div class="cnt">
                <strong class="text-sm">{translations.conf?.cloud?.title ?? "Cloud connections"}</strong>
                <a href="{wiki('cloud-connections')}" target="_blank" class="float-right">&#9432;</a>
                <input type="hidden" name="c" value="true"/>
                {#if sysinfo?.features?.includes('cloud')}
                <div class="my-1">
                    <label><input type="checkbox" name="ce" value="true" bind:checked={configuration.c.e} class="rounded mb-1"/> {translations.conf?.cloud?.ams ?? "AMS reader cloud"}</label>
                    {#if configuration.c.e}
                        <div class="ml-6">
                            <label for="cp">Protocol</label>
                            <select name="cp" bind:value={configuration.c.p} class="in-s">
                                {#if configuration.c.p == 0}
                                <option value={0} title="No longer recommended">UDP</option>
                                {/if}
                                <option value={1}>TCP</option>
                                <option value={2}>HTTP</option>
                            </select>
                        </div>
                        {#if cloudenabled}
                            <button type="button" on:click={cloudBind} class="text-blue-500 ml-6">Connect device to my cloud account</button>
                        {/if}
                    {/if}
                </div>
                {/if}
                <div class="my-1">
                    <label><input type="checkbox" class="rounded mb-1" name="ces" value="true" bind:checked={configuration.c.es}/> Flexpartner.Energy
                    {#if configuration?.c?.es}
                        <div class="pl-5">MAC: {sysinfo.mac}</div>
                        <div class="pl-5">Meter ID: {sysinfo.meter.id ? sysinfo.meter.id : "missing, required"}</div>
                        {#if sysinfo.mac && sysinfo.meter.id}
                            <div class="pl-2">
                                <QrCode value='{'{'}"mac":"{sysinfo.mac}","meter":"{sysinfo.meter.id}"{'}'}'/>
                            </div>
                        {/if}
                    {/if}
                </div>
                {#if sysinfo?.features?.includes('zc')}
                    <div class="my-1">
                        <label><input type="checkbox" name="cze" value="true" bind:checked={configuration.c.ze} class="rounded mb-1"/> ZmartCharge</label>
                    </div>
                    {#if configuration.c.ze}
                        <div class="my-1">
                            <input name="czt" bind:value={configuration.c.zt} type="text" class="in-s" placeholder="ZmartCharge token"/>
                        </div>
                    {/if}
                {/if}
            </div>
        {/if}
        {#if configuration?.p?.r?.startsWith("NO") || configuration?.p?.r?.startsWith("10YNO") || configuration?.p?.r?.startsWith('10Y1001A1001A4')}
            <div class="cnt">
                <strong class="text-sm">{translations.conf?.thresholds?.title ?? "Thresholds"}</strong>
                <a href="{wiki('tariff-thresholds')}" target="_blank" class="float-right">&#9432;</a>
                <input type="hidden" name="t" value="true"/>
                <div class="flex flex-wrap my-1">
                    {#each {length: 9} as _, i}
                    <label class="flex w-40 m-1">
                        <span class="in-pre">{i+1}</span>
                        <input name="t{i}" bind:value={configuration.t.t[i]} type="number" min="0" max="65535" class="in-txt w-full"/>
                        <span class="in-post">kWh</span>
                    </label>
                    {/each}
                </div>
                <label class="flex m-1">
                    <span class="in-pre">{translations.conf?.thresholds?.avg ?? "Average of"}</span>
                    <input name="th" bind:value={configuration.t.h} type="number" min="0" max="255" class="in-txt tr w-full"/>
                    <span class="in-post">{translations.common?.hours ?? "hours"}</span>
                </label>
            </div>
        {/if}
        {#if configuration?.u}
        <div class="cnt">
            <strong class="text-sm">{translations.conf?.ui?.title ?? "User interface"}</strong>
            <a href="{wiki('user-interface')}" target="_blank" class="float-right">&#9432;</a>
            <input type="hidden" name="u" value="true"/>
            <div class="flex flex-wrap">
                {#each uiElements as el}
                    <UiFeatureToggle cfg={configuration.u} item={el} {translations} />
                {/each}
                <div class="w-1/2">
                    {translations.conf?.ui?.lang ?? "Language"}
                    <select name="ulang" class="in-s" bind:value={configuration.u.lang} on:change={languageChanged}>
                        {#each languages as lang}
                            <option value={lang.code}>{lang.name}</option>
                        {/each}
                    </select>
                </div>
            </div>
        </div>
        {/if}
        {#if configuration?.i?.h && (sysinfo?.board > 20 || sysinfo?.chip == 'esp8266' || configuration?.i?.d?.d > 0)}
        <div class="cnt">
            <strong class="text-sm">{translations.conf?.hw?.title ?? "Hardware"}</strong>
            <a href="{wiki('hardware')}" target="_blank" class="float-right">&#9432;</a>
            {#if sysinfo.board > 20}
            <input type="hidden" name="i" value="true"/>
            <div class="flex flex-wrap">
                <div class="w-1/3">
                    {translations.conf?.hw?.han?.rx ?? "HAN RX"}<br/>
                    <select name="ihp" bind:value={configuration.i.h.p} class="in-f w-full">
                        <UartSelectOptions chip={sysinfo.chip}/>
                    </select>
                </div>
                <div class="w-1/3">
                    {translations.conf?.hw?.han?.tx ?? "HAN TX"}<br/>
                    <select name="iht" bind:value={configuration.i.h.t} class="in-l w-full">
                        <UartSelectOptions chip={sysinfo.chip}/>
                    </select>
                </div>
                <div class="w-1/3">
                    <label class="ml-2"><input name="ihu" value="true" bind:checked={configuration.i.h.u} type="checkbox" class="rounded mb-1"/> {translations.conf?.hw?.han?.pullup ?? "pullup"}</label>
                </div>
            </div>
            <div class="flex flex-wrap">
                <div class="w-1/3">
                    {translations.conf?.hw?.ap_btn ?? "AP button"}<br/>
                    <input name="ia" bind:value={configuration.i.a} type="number" min="0" max={gpioMax} class="in-f tr w-full"/>
                </div>
                <div class="w-1/3">
                    {translations.conf?.hw?.led?.title ?? "LED"}<br/>
                    <div class="flex">
                        <input name="ilp" bind:value={configuration.i.l.p} type="number" min="0" max={gpioMax} class="in-l tr w-full"/>
                    </div>
                </div>
                <div class="w-1/3">
                    <label class="ml-4"><input name="ili" value="true" bind:checked={configuration.i.l.i} type="checkbox" class="rounded mb-1"/> {translations.conf?.hw?.led?.inverted ?? "inverted"}</label>
                </div>
                <div class="w-full">
                    {translations.conf?.hw?.led?.rgb ?? "RGB"}<label class="ml-4"><input name="iri" value="true" bind:checked={configuration.i.r.i} type="checkbox" class="rounded mb-1"/> {translations.conf?.hw?.led?.inverted ?? "inverted"}</label><br/>
                    <div class="flex">
                        <input name="irr" bind:value={configuration.i.r.r} type="number" min="0" max={gpioMax} class="in-f tr w-1/3"/>
                        <input name="irg" bind:value={configuration.i.r.g} type="number" min="0" max={gpioMax} class="in-m tr w-1/3"/>
                        <input name="irb" bind:value={configuration.i.r.b} type="number" min="0" max={gpioMax} class="in-l tr w-1/3"/>
                    </div>
                </div>
                <div class="w-full">
                    <div class="my-1 pr-1 w-1/3">
                        {translations.conf?.hw?.led?.disable ?? "LED dis. GPIO"}
                        <input name="idd" bind:value={configuration.i.d.d} type="number" min="0" max={gpioMax} class="in-s tr"/>
                    </div>
                </div>
                <div class="my-1 w-1/3">
                    {translations.conf?.hw?.temp ?? "Temperature"}<br/>
                    <input name="itd" bind:value={configuration.i.t.d} type="number" min="0" max={gpioMax} class="in-f tr w-full"/>
                </div>
                <div class="my-1 pr-1 w-1/3">
                    {translations.conf?.hw?.temp_analog ?? "Analog temp"}<br/>
                    <input name="ita" bind:value={configuration.i.t.a} type="number" min="0" max={gpioMax} class="in-l tr w-full"/>
                </div>
                {#if sysinfo.chip != 'esp8266'}
                <div class="my-1 pl-1 w-1/3">
                    {translations.conf?.hw?.vcc?.title ?? "Vcc"}<br/>
                    <input name="ivp" bind:value={configuration.i.v.p} type="number" min="0" max={gpioMax} class="in-s tr w-full"/>
                </div>
                {/if}
                {#if configuration?.i?.v?.p > 0}
                <div class="my-1">
                    {translations.conf?.hw?.vcc?.divider ?? "Voltage divider"}<br/>
                    <div class="flex">
                        <input name="ivdv" bind:value={configuration.i.v.d.v} type="number" min="0" max="65535" class="in-f tr w-full" placeholder={translations.conf?.hw?.vcc?.div_vcc ?? "VCC"}/>
                        <input name="ivdg" bind:value={configuration.i.v.d.g} type="number" min="0" max="65535" class="in-l tr w-full" placeholder={translations.conf?.hw?.vcc?.div_gnd ?? "GND"}/>
                    </div>
                </div>
                {/if}
            </div> 
            {/if}
            {#if configuration?.i?.d?.d > 0}
            <div class="my-1 w-full">
                {translations.conf?.hw?.led?.behaviour?.title ?? "LED behaviour"}
                <select name="idb" bind:value={configuration.i.d.b} class="in-s">
                    <option value={0}>{translations.conf?.hw?.led?.behaviour?.enabled ?? "Enabled"}</option>
                    <option value={1}>{translations.conf?.hw?.led?.behaviour?.disabled ?? "Disabled"}</option>
                </select>
            </div>
            {/if}
            {#if isBusPowered(sysinfo.board)}
                Power saving:
                <select name="ip" bind:value={configuration.i.p} class="in-s">
                    <option value={0}>{translations.conf?.hw?.powersaving?.[0] ?? "Normal"}</option>
                    <option value={3}>{translations.conf?.hw?.powersaving?.[3] ?? "Extreme (Experimental)"}</option>
                </select>
            {/if}
            {#if sysinfo.chip == 'esp8266'}
            <input type="hidden" name="iv" value="true"/>
            <div class="my-1 flex flex-wrap">
                <div class="w-1/3">
                    {translations.conf?.hw?.vcc?.offset ?? "Vcc offset"}<br/>
                    <input name="ivo" bind:value={configuration.i.v.o} type="number" min="0.0" max="3.5" step="0.01" class="in-f tr w-full"/>
                </div>
                <div class="w-1/3 pr-1">
                    {translations.conf?.hw?.vcc?.multiplier ?? "Multiplier"}<br/>
                    <input name="ivm" bind:value={configuration.i.v.m} type="number" min="0.1" max="10" step="0.01" class="in-l tr w-full"/>
                </div>
                {#if sysinfo.board == 2 || sysinfo.board == 100}
                <div class="w-1/3 pl-1">
                    {translations.conf?.hw?.vcc?.boot ?? "Boot limit"}<br/>
                    <input name="ivb" bind:value={configuration.i.v.b} type="number" min="2.5" max="3.5" step="0.1" class="in-s tr w-full"/>
                </div>
                {/if}
            </div>
            {/if}
        </div>
        {/if}
        {#if configuration?.d && sysinfo?.features?.includes('rdebug')}
        <div class="cnt">
            <strong class="text-sm">{translations.conf?.debug?.title ?? "Debugging"}</strong>
            <a href="https://amsleser.no/blog/post/24-telnet-debug" target="_blank" class="float-right">&#9432;</a>
            <input type="hidden" name="d" value="true"/>
            <div class="mt-3">
                <label><input type="checkbox" name="ds" value="true" bind:checked={configuration.d.s} class="rounded mb-1"/> {translations.conf?.debug?.enable ?? "Enable debugging"}</label>
            </div>
            {#if configuration?.d?.s}
            <div class="bd-red">{translations.conf?.debug?.danger ?? "Disable when done"}</div>
            <div class="my-1">
                <label><input type="checkbox" name="dt" value="true" bind:checked={configuration.d.t} class="rounded mb-1"/> {translations.conf?.debug?.telnet ?? "Enable telnet"}</label>
            </div>
            {#if configuration.d.t}
            <div class="bd-red">{translations.conf?.debug?.telnet_danger ?? "Disable when done"}</div>
            {/if}
            <div class="my-1">
                <select name="dl" bind:value={configuration.d.l} class="in-s">
                    <option value={1}>Verbose</option>
                    <option value={2}>Debug</option>
                    <option value={3}>Info</option>
                    <option value={4}>Warning</option>
                </select>
            </div>
            {/if}
        </div>
        {/if}
    </div>
    <div class="grid grid-cols-3 mt-3">
        {#if data?.a}
        <div>
            <button type="button" on:click={factoryReset} class="btn-red">{translations.conf?.btn_reset ?? "Factory reset"}</button>
        </div>
        <div class="text-center">
            <button type="button" on:click={askReboot} class="btn-yellow">{translations.btn?.reboot ?? "Reboot"}</button>
        </div>
        {/if}
        {#if configuration}
        <div class="text-right">
            <button type="submit" class="btn-pri">{translations.btn?.save ?? "Save"}</button>
        </div>
        {/if}
    </div>
</form>

<Mask active={loading} message={translations.conf?.mask?.loading ?? "Loading"}/>
<Mask active={saving} message={translations.conf?.mask?.saving ?? "Saving"}/>
<Mask active={isFactoryReset} message={translations.conf?.mask?.reset ?? "Factory reset"}/>
<Mask active={isFactoryResetComplete} message={translations.conf?.mask?.reset_done ?? "Done"}/>
