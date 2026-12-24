Weather Icons
=============

:link_to_translation:`zh_CN:[中文]`

The LCD UI maps Open-Meteo WMO (World Meteorological Organization) ``weather_code`` and ``is_day``
values to 24×24 white-on-transparent PNG icons stored at ``/data/ui/shared/images/weather/``
(source tree: ``components/minihub_lcd/ui_styles/_shared/images/weather/``). At runtime, LVGL
tints each icon with the active UI style's ``theme.weather`` color (the table previews below are
rendered on a dark badge for legibility on light documentation pages).

Attribution
-----------

* **Icon artwork:** `QWeather Icons (qwd/Icons) <https://github.com/qwd/Icons>`_ — artwork under
  `CC BY 4.0 <https://creativecommons.org/licenses/by/4.0/>`_, code under MIT.
  The bundled PNG files are rasterized from the upstream SVG icons listed in the table below.
* **Weather codes:** WMO (World Meteorological Organization) Weather interpretation codes
  (WMO 4677) returned by `Open-Meteo <https://open-meteo.com/>`_ via ``GET /api/weather``.

Icon mapping
------------

.. list-table::
   :header-rows: 1
   :widths: 10 14 10 24 14 28

   * - Icon
     - WMO code
     - ``is_day``
     - Icon file
     - qwd/Icons ID
     - Meaning
   * - .. image:: ../../_static/weather/clear_day.png
          :width: 28px
          :alt: Clear sky (day)
     - ``0``
     - ``true``
     - ``clear_day.png``
     - ``100.svg``
     - Clear sky (day)
   * - .. image:: ../../_static/weather/clear_night.png
          :width: 28px
          :alt: Clear sky (night)
     - ``0``
     - ``false``
     - ``clear_night.png``
     - ``150.svg``
     - Clear sky (night)
   * - .. image:: ../../_static/weather/mainly_clear_day.png
          :width: 28px
          :alt: Mainly clear (day)
     - ``1``
     - ``true``
     - ``mainly_clear_day.png``
     - ``102.svg``
     - Mainly clear (day)
   * - .. image:: ../../_static/weather/mainly_clear_night.png
          :width: 28px
          :alt: Mainly clear (night)
     - ``1``
     - ``false``
     - ``mainly_clear_night.png``
     - ``152.svg``
     - Mainly clear (night)
   * - .. image:: ../../_static/weather/partly_cloudy_day.png
          :width: 28px
          :alt: Partly cloudy (day)
     - ``2``
     - ``true``
     - ``partly_cloudy_day.png``
     - ``101.svg``
     - Partly cloudy (day)
   * - .. image:: ../../_static/weather/partly_cloudy_night.png
          :width: 28px
          :alt: Partly cloudy (night)
     - ``2``
     - ``false``
     - ``partly_cloudy_night.png``
     - ``151.svg``
     - Partly cloudy (night)
   * - .. image:: ../../_static/weather/cloudy.png
          :width: 28px
          :alt: Overcast
     - ``3``
     - any
     - ``cloudy.png``
     - ``104.svg``
     - Overcast
   * - .. image:: ../../_static/weather/fog.png
          :width: 28px
          :alt: Fog
     - ``45``
     - any
     - ``fog.png``
     - ``501.svg``
     - Fog
   * - .. image:: ../../_static/weather/dense_fog.png
          :width: 28px
          :alt: Depositing rime fog
     - ``48``
     - any
     - ``dense_fog.png``
     - ``509.svg``
     - Depositing rime fog
   * - .. image:: ../../_static/weather/drizzle.png
          :width: 28px
          :alt: Drizzle
     - ``51``, ``53``, ``55``
     - any
     - ``drizzle.png``
     - ``309.svg``
     - Drizzle (light / moderate / dense)
   * - .. image:: ../../_static/weather/freezing_rain.png
          :width: 28px
          :alt: Freezing rain or drizzle
     - ``56``, ``57``, ``66``, ``67``
     - any
     - ``freezing_rain.png``
     - ``313.svg``
     - Freezing rain / drizzle
   * - .. image:: ../../_static/weather/rain_light.png
          :width: 28px
          :alt: Slight rain
     - ``61``
     - any
     - ``rain_light.png``
     - ``305.svg``
     - Slight rain
   * - .. image:: ../../_static/weather/rain.png
          :width: 28px
          :alt: Moderate rain
     - ``63``
     - any
     - ``rain.png``
     - ``306.svg``
     - Moderate rain
   * - .. image:: ../../_static/weather/rain_heavy.png
          :width: 28px
          :alt: Heavy rain
     - ``65``
     - any
     - ``rain_heavy.png``
     - ``307.svg``
     - Heavy rain
   * - .. image:: ../../_static/weather/snow_light.png
          :width: 28px
          :alt: Slight snowfall
     - ``71``
     - any
     - ``snow_light.png``
     - ``400.svg``
     - Slight snowfall
   * - .. image:: ../../_static/weather/snow.png
          :width: 28px
          :alt: Moderate snowfall
     - ``73``
     - any
     - ``snow.png``
     - ``401.svg``
     - Moderate snowfall
   * - .. image:: ../../_static/weather/snow_heavy.png
          :width: 28px
          :alt: Heavy snowfall
     - ``75``
     - any
     - ``snow_heavy.png``
     - ``402.svg``
     - Heavy snowfall
   * - .. image:: ../../_static/weather/sleet.png
          :width: 28px
          :alt: Snow grains or sleet
     - ``77``
     - any
     - ``sleet.png``
     - ``404.svg``
     - Snow grains / sleet
   * - .. image:: ../../_static/weather/shower_day.png
          :width: 28px
          :alt: Rain showers (day)
     - ``80``, ``81``, ``82``
     - ``true``
     - ``shower_day.png``
     - ``300.svg``
     - Rain showers (day)
   * - .. image:: ../../_static/weather/shower_night.png
          :width: 28px
          :alt: Rain showers (night)
     - ``80``, ``81``, ``82``
     - ``false``
     - ``shower_night.png``
     - ``350.svg``
     - Rain showers (night)
   * - .. image:: ../../_static/weather/snow_shower_day.png
          :width: 28px
          :alt: Snow showers (day)
     - ``85``, ``86``
     - ``true``
     - ``snow_shower_day.png``
     - ``407.svg``
     - Snow showers (day)
   * - .. image:: ../../_static/weather/snow_shower_night.png
          :width: 28px
          :alt: Snow showers (night)
     - ``85``, ``86``
     - ``false``
     - ``snow_shower_night.png``
     - ``457.svg``
     - Snow showers (night)
   * - .. image:: ../../_static/weather/thunderstorm.png
          :width: 28px
          :alt: Thunderstorm
     - ``95``
     - any
     - ``thunderstorm.png``
     - ``302.svg``
     - Thunderstorm
   * - .. image:: ../../_static/weather/thunder_hail.png
          :width: 28px
          :alt: Thunderstorm with hail
     - ``96``, ``99``
     - any
     - ``thunder_hail.png``
     - ``304.svg``
     - Thunderstorm with hail
