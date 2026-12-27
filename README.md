<h1>LED Clock</h1>

<img align="right" src="hardware/images/Clock5.jpg" alt="Clock" width="400" />

<p>Clock with WS2812 LEDs, controlled by an <b>ESP32</b> (e.g. Seeed XIAO ESP32C5, XIAO ESP32S3, or any other ESP32 with WiFi and sufficient flash) running <b>ESP-IDF 6.1</b>.</p>
<p>The original NodeMCU v2 / ESP8266 Arduino sketch is preserved as a legacy variant in <a href="source/esp8266-arduino/README.md">source/esp8266-arduino/README.md</a>.</p>
<p><span style="color: red">DO NOT EXPOSE THE CLOCK TO THE INTERNET<br/>The clock stores your WiFi credentials and supports remote updates</span></p>

<h2>Features</h2>
<ul>
  <li>Configurable colors for hour, minute, and second</li>
  <li>Automatic brightness control with configurable min/max range</li>
  <li>NTP time synchronization with timezone and DST support</li>
  <li>Manual time setting (persists across soft reboots)</li>
  <li>Manual and automatic time-triggered On/Off</li>
  <li>Modern responsive Web-UI (Dark/Light mode, DE/EN, live clock preview)</li>
  <li>HTTPS enabled by default with automatic HTTP &rarr; HTTPS redirect</li>
  <li>OTA firmware updates</li>
  <li>Configurable WiFi regulatory country code</li>
</ul>

<h2>Setup &amp; Build (ESP-IDF 6.1)</h2>
<ol>
  <li>Activate your ESP-IDF 6.1 environment and enter <code>source/esp32-idf/</code>:
<pre>cd source/esp32-idf
idf.py set-target esp32c5   # or: idf.py set-target esp32s3
idf.py menuconfig           # optional: GPIOs, default password, HTTPS, WiFi country default
idf.py build flash monitor</pre>
  </li>
  <li><b>Storage Partition:</b> Uses LittleFS (wear-leveling) at <code>/storage</code> for <code>settings.json</code>, Web-UI assets (<code>www/</code>), and optional custom TLS certificates (<code>certs/</code>).</li>
  <li><b>Custom HTTPS Certificate (optional):</b> Run <code>source/esp32-idf/make-cert.sh</code> to generate your own ECDSA P-256 certificate in <code>source/esp32-idf/storage/certs/</code> before flashing.</li>
</ol>

<h2>First Start &amp; Usage</h2>
<ul>
  <li>Power on the Clock and connect to the SoftAP <code>Clock-xxxxxx</code> using the password configured in <code>menuconfig</code> (default: <code>clock1234</code>).</li>
  <li>Open <code>https://192.168.4.1</code> in your browser (HTTP on port 80 redirects automatically to HTTPS).</li>
  <li>Enter your WiFi SSID, password, and regulatory country code, then save. The clock connects, disables the SoftAP, and syncs time via NTP.</li>
  <li>For <b>OTA firmware updates</b>, upload <code>build/led_clock.bin</code> in the Web-UI using the configured device name as username and the password from <code>menuconfig</code>.</li>
</ul>

<h2>Web-UI</h2>
<p>
<a href="images/Clock-ESP32.png"><img src="images/Clock-ESP32.png" alt="Web-UI" width="350" border="1px"/></a>
</p>

<h2 id="hardware">Hardware</h2>

<h3>Material</h3>
<ul>
  <li>ESP32 module with WiFi and 8 MB Flash (e.g. Seeed XIAO ESP32C5 or XIAO ESP32S3; other ESP32 boards are also supported)</li>
  <li>Buck converter 12V to 5V</li>
  <li>60x WS2812 LEDs on PCB (or a 60-LED WS2812 ring)</li>
  <li>Photoresistor GL5539 + 100 k&Omega; resistor (voltage divider: <code>3V3 &rarr; LDR &rarr; GPIO1 &rarr; 100 k&Omega; &rarr; GND</code>)</li>
  <li>3D-printed housing</li>
  <li>Acrylic glass front plate</li>
</ul>

<p><img src="images/Clock-ESP32.sch.png" width="700" alt="ESP32 schematic"/></p>

<h3>Default Pins</h3>
<p>All pins can be adjusted via <code>idf.py menuconfig</code> &rarr; <i>LED Clock Configuration</i>:</p>
<ul>
  <li><b>ESP32-C5:</b> WS2812 Data = <code>GPIO25</code>, LDR ADC = <code>GPIO1</code></li>
  <li><b>ESP32-S3 / other ESP32:</b> WS2812 Data = <code>GPIO2</code>, LDR ADC = <code>GPIO1</code></li>
</ul>

<h3>3D Print</h3>
<p>The OpenSCAD file to 3D print the housing is in the <a href="hardware/">hardware</a> folder. STL files are available at <a href="https://www.thingiverse.com/thing:3130435">Thingiverse</a>.<br/>
An alternative to 3D printing is to use a WS2812 LED ring with 60 LEDs.</p>

<p>
<a style="vertical-align: top" href="hardware/images/Clock1.jpg"><img src="hardware/images/Clock1.jpg" alt="clock 1" width="250" border="1px"/></a>
<a style="vertical-align: top" href="hardware/images/Clock2.jpg"><img src="hardware/images/Clock2.jpg" alt="clock 2" width="250" border="1px"/></a>
<a style="vertical-align: top" href="hardware/images/Clock3.jpg"><img src="hardware/images/Clock3.jpg" alt="clock 3" width="250" border="1px"/></a>
<a style="vertical-align: top" href="hardware/images/Clock4.jpg"><img src="hardware/images/Clock4.jpg" alt="clock 4" width="250" border="1px"/></a>
</p>
