// Settings of the gas estimate, all in one place. The estimate is off until GAS_PER_DEGREE is filled in.
// Every house has different numbers. How to get them from your gas meter: README, "Gas estimate".
#pragma once

#ifndef GAS_PER_DEGREE
#define GAS_PER_DEGREE 0.0f   // m3/h per °C between heating water and room; 0 = estimate off
#define GAS_PER_WARMING 0.0f  // m3/h per °C/h of heating water warming over the last 10 minutes
#define GAS_TANK 0.0f         // m3/h while heating the hot water tank
#define GAS_MAX 0.0f          // m3/h, the most the boiler can burn
#endif

// Price per m3. 0 = no cost shown. On ESP32-C3 it can also be changed on the web page, the saved value then wins.
#ifndef GAS_PRICE
#define GAS_PRICE 0.0f
#endif
#ifndef GAS_CURRENCY
#define GAS_CURRENCY ""  // shown after the cost, plain text such as "EUR"
#endif
