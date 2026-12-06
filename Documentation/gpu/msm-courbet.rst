=====================
Courbet display port
=====================

The Courbet display extensions are adapted from MiCode's
``Xiaomi_Kernel_OpenSource`` branch ``courbet-r-oss``, commit
``de8d0006e5c9c7aeae530438813a019e4df5e21f``. They use the existing
``CONFIG_MACH_XIAOMI_COURBET`` board option and ``CONFIG_DRM_MSM_DSI_STAGING``.
The extra DSI objects are selected only for Courbet. Shared driver changes
are guarded by the board option.

The supported panels are K9A 36-02-0a and 42-02-0b. Their existing device
trees provide 1080x2400 timings at **60 Hz and 90 Hz**. The port keeps those
timings and uses their commands for HBM, dimming, flat mode and AOD.

Panel behavior
==============

The K9A backlight flag selects the vendor brightness byte order. Normal
brightness is cached while HBM or AOD owns the panel brightness register.
Disabling HBM restores the cached brightness, including the brightness
payload in the HBM-off sequence. Dimming is enabled after the delay specified
by ``qcom,mdss-panel-on-dimming-delay``.

Leaving AOD sends the panel's NOLP sequence, then reapplies the active timing
command. This restores 90 Hz when the NOLP sequence itself selects 60 Hz.

ESD checking uses both the error GPIO and register status checks. The
42-02-0b panel's offset commands run before its status register is read.
GPIO and polling recovery are serialized, and the interrupt is released
before the connector is destroyed.

The SDE changes bring across Xiaomi's SDMMAGPIE instantaneous bandwidth
votes and continuous histogram notifications. ``CONFIG_DRM_SDE_XLOG_DEBUG``
selects panic and memory dumps for debugging. Its default is disabled, using
the vendor's log-only dump behavior.

Connector attributes
====================

The following attributes are created under the Courbet DSI connector, for
example ``/sys/class/drm/card0-DSI-1/``, when its panel enables
``qcom,dispparam-enabled``:

``disp_param``
    Accepts Xiaomi DisplayFeature command values, including HBM on
    (``0x10000``), HBM off (``0xf0000``), dimming on (``0xf00``), dimming off
    (``0xe00``), flat mode on (``0x5000000``) and flat mode off (``0x6000000``).
    Command sets absent from the panel device tree have no effect. Reading
    this attribute returns no data; the bootloader white point is in
    ``wp_info``.

``doze_backlight`` and ``doze_brightness``
    Read the selected AOD brightness. ``doze_backlight`` also accepts
    0 (unspecified), 1 (HBM), 2 (LBM) and 3 (return to normal). Selecting
    HBM or LBM before an LP transition caches the choice for that transition.

``thermal_hbm_disabled``
    Reads or sets the thermal HBM limit as a boolean. Releasing the limit
    restores HBM if it is still requested.

``dynamic_fps``
    Reads the active mode's refresh rate. Mode changes notify sysfs readers.

``wp_info``
    Reads the white point supplied by ``androidboot.oled_wp=``.

``mipi_reg``
    Uses the vendor diagnostic format: a decimal read flag and read length,
    followed by hexadecimal DSI packet bytes. Each packet contains type,
    last-command flag, channel, acknowledgement flag, delay, two-byte big
    endian payload length, and payload. Reads accept one packet and at most
    64 returned bytes. Write streams must end with a last-command packet.
    Reading the attribute returns the most recent successful read result.

The existing display-device ``hbm``, ``doze_status`` and ``doze_mode``
attributes use the same panel state as these connector interfaces.

Validation
==========

The port was checked without building the kernel. Static checks covered
command/state table alignment, the vendor property names, both panel timing
and command streams, C syntax in the new helpers, and preservation of shared
C code with the Courbet guard disabled. Each change is committed separately
with sign-off.

All 67 command/state entries were aligned, and all 316 DSI packets in the
two panel files had valid lengths and batch endings. The 24 feature/status
command sets per panel matched the Xiaomi release; existing initialization
sequences were preserved. Shared C token checks passed for 12 files with
Courbet disabled. Checkpatch reported no code errors or warnings, excluding
its generic reminder to review MAINTAINERS when adding files.

Device validation still needs to cover both panel variants: cold boot,
60/90 Hz switching, brightness ramps, HBM and its thermal limit, AOD entry
and exit at both refresh rates, repeated suspend/resume, and ESD recovery.
