# Annoyatron
The ultimate prank noisemaker toy that you can customize yourself!
This project originally focuses on arduino compatible code that runs on an AtTINY402 8pin microcontroller powered by a 3v 2032 battery and a typical PC speaker.  
I've now ported it to run on the STC8G1K08A chip as well. 
Both chips work perfectly off of a 3v coin cell and support incredibly low power sleep states, so the toys can supposedly run for years on a single battery.  
Notes about power draw: (By my measurements with a fluke 17b+ meter)
The AtTINY402 consumes only 0.7 µA (that's MICROamps) when it is in sleep mode, and 23-28mA (milliamps) when it is playing a sound. I think I might be able to get that current draw down a bit with better code...
The STC8 consumes 1.2µA in sleep, but less than 12.5mA when it plays a sound. 

The project is intended to allow me to add new features to the ones that are included on many of these super inexpensive gizmos you can get online. The toys themselves have exposed programming pins on them so adding updated firmware to them is really really easy. 
The devices I've found which use the attiny402 chips have been kind enough to leave the firmware as readable (no burned fuses) so you can easily pull the firmware off of the device yourself. - I don't actually know how to read machine code, so I took the observation route instead. 
I mostly just wanted to add "BIOS Error Beep Code" sounds to the thing, but I kind of went down the rabbit hole pretty deep.   
I found that the chips themselves are only like 50 cents a piece, and coin cell battery holders are only about 1$ in bulk, so I ordered 15 of each.  The chips are a pretty small SOIC footprint, but soldering them to a little SOIC to breadboard friendly 8 pin DIP was easy and good practice too.  You can get PC Speakers in bulk for 10 cents a piece. 

My fascination with prank noisemakers started out over 30 years ago when I had hidden a light sensitive buzzer in my coworkers office, which he was convinced was due to a bad light fixture, and caused him to sit in his windowless office completely in the dark because "That damned light is driving me NUTS!".   (Sorry Ron!)
After that, I made some with 555 timers, running off of a 9v battery which would emit a sharp tenth-of-a-second chirp every 6-7 minutes or so which was IMPOSSIBLE to find. - but the battery life was terrible and left me wanting more.

Recently I stumbled onto these noisemaker pranks which advertised a battery life of "years" and I had to see how they worked.
Under the speaker was hidden a tiny 8 pin microcontroller which I had never seen before.  An atmel AtTINY402 microcontroller, which I learned uses the AVRxt core, upgraded from the classic AVR, with 16-bit instructions and better efficiency. Single-pin UPDI interface for programming and better efficiency.   That means it can be programmed from the arduino IDE using nothing more than an ftdi usb to serial adapter and a 47k resistor between rx and tx. Slick!
 - And the upside of this device is that I will be able to use it with some of my little "occasional use led flasher projects", but that's for another day.

The built in features of one of the devices I had picked up could play 7 different sounds.  It would repeat the sounds at an interval from around 5 minutes to 45 minutes or so.  It's not random, but it sure seems like it is.  Best I could determine from my measurements using an audio spectrometer, an oscilloscope and a stopwatch, was that the table of sounds was like this:
(Oscilloscope readings measured from PA2... It might have made more sense if I measured from PA1, but this is what you get.)
The first sound mode plays a loud 3750hz signal at roughly 50% duty cycle for 750ms. 
The second sound mode plays the same frequency and length, but at ~99% (2/255) duty cycle, which makes it sound quieter. 
The third mode plays 6000hz at ~50% duty for the same time. 
the 4th mode plays a 10khz signal which fades in (by varying the duty cycle) over 123 steps of about 8 ms each (so about 1 s), 1.25 s hold at about 50%, before fading out like it faded in.
The 5th mode repeats the same fade in and out method but with a 13.5khz signal. 
Mode 6 plays a "cricket" sound. a single chirp consisting of three different length consecutive 4khz sweeping sounds which I will detail here:
We receive 3 4000hz consecutive pulses in the single cricket sound. 
Starting at 84-85% duty cycle and sweeps to ~51-52% over 9.4ms, then back out to 98% over the next 18.4ms. 
it then fades back in to approximately 52% duty cycle over the next 13.7ms, and out to 98% duty cycle over 18.6ms.
then it then fades back in to 52% duty cycle over 13.7ms again, and out to 98% duty over 14.6ms where it continues playing (at 98% duty) for another 103.6ms.  total playtime is just short of 200ms. 
Mode 7 plays the 4khz cricket sound but with 5 pulses instead of 3 and it repeats it twice. Total play time is 520ms.  
The selected sound is retained by the device when powered off and on again, but the interval table is reset to the default.  

the stock fuses on the atTiny402 are set to: 0x001280: 00 00 02 FF 00 F6 07 00 00 xx xx xx xx xx xx xx

I did manage to pull out the "interval timings table" from the firmware on mine.  each device seems to pick a different "default time before the first beep" time, which looks to be based on the attiny402's burned in serial number, so it makes it seem like they are actually random when they aren't. The 32 interval values (in seconds) are 300, 1463, 525, 917, 736, 554, 1481, 701, 1475, 1186, 1307, 1633, 816, 530, 2215, 2634, 714, 1291, 1650, 1416, 689, 1455, 2073, 2270, 1491, 330, 2466, 2618, 2116, 745, 542, and 2430.

Complementary drive: TCA0 runs in single-slope PWM, with CMP1 and CMP2 given the same value. PA2 has its invert bit set, so it is the exact opposite of PA1. Duty near 50% is loud, and duty near 0% is nearly DC across the speaker, which is quiet.
Idle state: between sounds both speaker pins are inputs with pull-ups, so there is no current through the speaker.
Starting point in the interval table: on the very first boot, EEPROM[0] is set from the chip's serial number (a value from 0 to 31). Every unit then starts at a different place in the 32-entry sequence. EEPROM[1] holds the selected sound.
Power-up behavior: the first sound plays about 1 second after power-up. The second plays after only interval/20 + 300 seconds, and after that the table is followed normally.
Button press: the sound advances immediately on the press, not on release. It plays after a 100 ms pause and is cut short if you press again.
Mode changes: they reset the table position to entry 0 and the timer to zero.

If the button is pressed briefly, the sound advances to the next one in the list and plays the newly selected sound.   
If the button is held down for 5 seconds, the device will beep 5 times to indicate the new mode is set, and it adjusts the interval timing operation to be ten times faster. 
If it is held down for an additional 5 seconds or so, the device beeps 10 times, and adjusts the interval timing operation to be 50 times slower. 
The timing interval mode returns to regular rate after powering it off and on again.

NEW MODES: The first new mode I added was the infamous "PC Bios error code" for "HELP, I HAVE NO RAM". You've all heard it before... BEEEEEP BEEEEEEP BEEEEEEP (repeating)
and while I was at it, I wanted to be able to select any sound, any pitch, any duty cycle, any quantity, length, and duration between consecutive pulses. Take a look at the code and see how that was done. 

Phew! that's a lot of rambling... data overload?  I spent so much time making sure I got all the facts right that I've probably made mistakes, and repeated myself...






