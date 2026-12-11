.. zephyr:code-sample:: rpi_ota
   :name: RPi Connect OTA demo

   Tests the RPi Connect OTA feature on Zephyr.

Overview
********

This sample uses the RPi Connect service to perform OTA firmware
upgrades.

It tests the pico-sdk RPi Connect OTA library using the Zephyr RPi
Connect library implementation in
https://github.com/raspberrypi/pico-sdk/pull/3332

Building
********

This application runs on a Raspberry Pi Pico 2W that must be partitioned
with ``picotool``. The expected partition layout looks like this:

.. code-block:: text

   un-partitioned_space : S(rw) NSBOOT(rw) NS(rw), uf2 { 'absolute' }
   partitions:
     0(A)       00002000->001f1000 S(rw) NSBOOT(rw) NS(rw), id=0000000000000000, "Main A", uf2 { 'rp2350-arm-s', 'rp2350-riscv' }, arm_boot 1, riscv_boot 1
     1(B w/ 0)  001f1000->003e0000 S(rw) NSBOOT(rw) NS(rw), id=0000000000000000, "Main B", uf2 { 'rp2350-arm-s', 'rp2350-riscv' }, arm_boot 1, riscv_boot 1
     2(A)       003e0000->003e2000 S(rw) NSBOOT(rw) NS(rw), id=746d656673665f6f, "FFS storage area", uf2 { 'data' }, arm_boot 1, riscv_boot 1


Where partitions 0 and 1 hold the A/B firmwares and partition 2 is
formated for FFS and contains a RPi Connect authorization token.

This partition layout can be flashed into the board by generating the
partition table first, based on a description like this:

.. code-block:: text

   {
     "version": [1, 0],
     "unpartitioned": {
       "families": ["absolute"],
       "permissions": {
         "secure": "rw",
         "nonsecure": "rw",
         "bootloader": "rw"
       }
     },
     "partitions": [
       {
         "name": "Main A",
         "id": 0,
         "size": "1980K",
         "families": ["rp2350-arm-s", "rp2350-riscv"],
         "permissions": {
           "secure": "rw",
           "nonsecure": "rw",
           "bootloader": "rw"
         }
       },
       {
         "name": "Main B",
         "id": 0,
         "size": "1980K",
         "families": ["rp2350-arm-s", "rp2350-riscv"],
         "permissions": {
           "secure": "rw",
           "nonsecure": "rw",
           "bootloader": "rw"
         },
         "link": ["a", 0]
       },
       {
         "name": "FFS storage area",
         "id": "0x746d656673665f6f",
         "size": "8K",
         "families": ["data"],
         "permissions": {
           "secure": "rw",
           "nonsecure": "rw",
           "bootloader": "rw"
         }
       }
     ]
   }

using ``picotool``:

.. code-block:: console

   picotool partition create pt.json pt.uf2
   picotool load -v pt.uf2
   picotool reboot -u

To format the ffs partition and store the token in it, generate the
filesystem using the ``ffsgen`` tool from a config file like this:

.. code-block:: text

   # Auto-generated ffs provisioning config
   1 connect_token

where ``connect_token`` is a file containing the token string. To
generate the filesystem as a uf2 image, run:

.. code-block:: console

   ffsgen ffs.cfg ffs_blob.bin 4096
   picotool uf2 convert ffs_blob.bin ffs_blob.uf2 --family data

And flash it with:

.. code-block:: console

   picotool load -v ffs_blob.uf2

Then, to generate the firmware, first build it with west as usual:

.. zephyr-app-commands::

   :zephyr-app: samples/rpi_ota
   :board: rpi_pico2/rp2350a/m33_0/w
   :goals: build

and then use picotool to generate the uf2 from the ``elf`` file and seal
it:

.. code-block:: console

   picotool uf2 convert build/zephyr/zephyr.elf -t elf zephyr.uf2
   picotool seal --hash zephyr.uf2 --major X --minor Y zephyr_sealed.uf2

setting the desired major and minor version numbers.

Then flash it:

.. code-block:: console

   picotool load -v -p 0 zephyr_sealed.uf2

To generate firwmares for OTA deployment, follow the same procedure:
``west build``, ``picotool uf2 convert``, ``picotool seal``.

Running
*******

Use the Zephyr shell to connect to a wifi access point:

.. code-block:: console

   $ wifi connect -s <ssid> -p <key> -k <security_type>

and wait for the connection to stablish and for the DHCP client to
finish:

.. code-block:: console

   Connected
   [00:02:35.779,000] <inf> rpi_ota: DHCP done. IP Address: xxx.xxx.xxx.xxx

To start the OTA process, run:

.. code-block:: console

   $ rpi_ota start

If there's a pending deployment or a deployment that needs to be
resumed, it will search for it and start applying it. Otherwise, it will
start an event listener and wait for RPi Connect OTA requests.

.. code-block:: console

   [00:00:34.387,000] <dbg> rpi_ota.cmd_ota_start: Server time: 1796984110
   [00:00:34.391,000] <dbg> rpi_ota.cmd_ota_start: Board serial number: 0000000000000000
   [00:00:37.126,000] <inf> rpi_connect_ota: Boot partition was: 0

   [00:00:42.559,000] <inf> rpi_ota: Event listener started

Once a deployment is done, it will reboot into the new firmware:

.. code-block:: console

   [00:01:55.465,000] <inf> rpi_ota: Starting update
   [00:02:13.199,000] <inf> rpi_ota: Update done
   [00:02:13.201,000] <inf> rpi_connect_ota: Update info: family_id=0xe48bff59, total_blocks=3058, rxed_blocks=3058, rxed_data_index=0

   [00:02:13.213,000] <inf> rpi_ota: Download succeeded for deployment ID= (1565696 bytes sha256=711e3e9be9614b0003dc3f98e17b31da080e4d24ca3d98925c68818f17d46b2a)
   [00:02:13.240,000] <inf> rpi_ota: Rebooting to apply update...
   [00:02:13.243,000] <inf> rpi_connect_ota: Rebooting to flash update at 0x101f1000

To confirm the deployment, connect to the access point and run
``rpi_ota start`` again:

.. code-block:: console

   $ rpi_ota start
   [00:01:04.198,000] <dbg> rpi_ota.cmd_ota_start: Server time: 1796984359
   [00:01:04.203,000] <dbg> rpi_ota.cmd_ota_start: Board serial number: 0000000000000000
   [00:01:06.952,000] <inf> rpi_connect_ota: Update applied; reporting success for deployment ID=d458abb2-f039-4e98-839f-dec7f1c2eb8a

   [00:01:06.961,000] <inf> rpi_connect_ota: Completing deployment ID=d458abb2-f039-4e98-839f-dec7f1c2eb8a

   [00:01:09.709,000] <inf> rpi_connect_ota: Boot partition was: 1

   [00:01:09.713,000] <inf> rpi_connect_ota: Flash update detected

   [00:01:09.720,000] <inf> rpi_connect_ota: Flash update base was: 101f1000

   [00:01:15.185,000] <inf> rpi_ota: Event listener started
