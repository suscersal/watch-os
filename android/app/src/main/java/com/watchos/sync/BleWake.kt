package com.watchos.sync

import android.Manifest
import android.annotation.SuppressLint
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothProfile
import android.bluetooth.BluetoothStatusCodes
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanFilter
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.Context
import android.content.pm.PackageManager
import android.os.Build
import android.os.ParcelUuid
import java.util.UUID
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

/**
 * BLE-«будильник» часов. Часы держат Wi-Fi выключенным, чтобы экономить память и батарею, и рекламируют по BLE
 * сервис с одной характеристикой для записи. Мы записываем туда токен сопряжения (16 байт) или, если токена нет,
 * код уведомлений (6 цифр ASCII); часы проверяют значение, включают Wi-Fi, и дальше работает обычное TCP-подключение.
 * Данные по BLE не передаются. Вызывать только из фонового потока: метод блокируется до ~15 секунд.
 */
object BleWake {
    val SERVICE: UUID = UUID.fromString("7a1c0001-5f3b-4d7e-9a2b-6c0e5b8d1f01")
    val CHAR: UUID = UUID.fromString("7a1c0002-5f3b-4d7e-9a2b-6c0e5b8d1f01")

    fun hasPermission(c: Context): Boolean =
        if (Build.VERSION.SDK_INT >= 31)
            c.checkSelfPermission(Manifest.permission.BLUETOOTH_SCAN) == PackageManager.PERMISSION_GRANTED &&
                c.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) == PackageManager.PERMISSION_GRANTED
        else
            c.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED

    /** Что записать в характеристику: токен, а если его нет, то код уведомлений. */
    fun payload(c: Context): ByteArray? {
        val p = c.getSharedPreferences("watch", Context.MODE_PRIVATE)
        val hex = p.getString("token", null)
        if (hex != null && hex.length == Proto.TOKEN_LEN * 2) {
            try { return ByteArray(Proto.TOKEN_LEN) { hex.substring(it * 2, it * 2 + 2).toInt(16).toByte() } } catch (_: NumberFormatException) {}
        }
        val code = p.getString("notify_code", "") ?: ""
        return if (code.length == 6) code.toByteArray(Charsets.US_ASCII) else null
    }

    /** true, если часы приняли запись (они поднимают Wi-Fi; подключаться по TCP можно через 2-5 секунд). */
    @SuppressLint("MissingPermission")
    fun wake(c: Context, timeoutMs: Long = 12000): Boolean {
        if (!hasPermission(c)) return false
        val data = payload(c) ?: return false
        val adapter: BluetoothAdapter = (c.getSystemService(Context.BLUETOOTH_SERVICE) as? BluetoothManager)?.adapter ?: return false
        if (!adapter.isEnabled) return false
        val prefs = c.getSharedPreferences("watch", Context.MODE_PRIVATE)
        val cached = prefs.getString("ble_addr", null)
        if (cached != null && BluetoothAdapter.checkBluetoothAddress(cached) &&
            writeTo(c, adapter.getRemoteDevice(cached), data, 5000)) return true
        val dev = scan(adapter, timeoutMs) ?: return false
        prefs.edit().putString("ble_addr", dev.address).apply()          // следующий раз подключаемся без сканирования
        return writeTo(c, dev, data, 6000)
    }

    @SuppressLint("MissingPermission")
    private fun scan(adapter: BluetoothAdapter, timeoutMs: Long): BluetoothDevice? {
        val scanner = adapter.bluetoothLeScanner ?: return null
        val latch = CountDownLatch(1)
        var found: BluetoothDevice? = null
        val cb = object : ScanCallback() {
            override fun onScanResult(callbackType: Int, result: ScanResult) { found = result.device; latch.countDown() }
            override fun onScanFailed(errorCode: Int) { latch.countDown() }
        }
        val filter = ScanFilter.Builder().setServiceUuid(ParcelUuid(SERVICE)).build()
        val settings = ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build()
        scanner.startScan(listOf(filter), settings, cb)
        latch.await(timeoutMs, TimeUnit.MILLISECONDS)
        scanner.stopScan(cb)
        return found
    }

    @Suppress("DEPRECATION")
    @SuppressLint("MissingPermission")
    private fun writeTo(c: Context, dev: BluetoothDevice, data: ByteArray, timeoutMs: Long): Boolean {
        val done = CountDownLatch(1)
        var ok = false
        val cb = object : BluetoothGattCallback() {
            override fun onConnectionStateChange(g: BluetoothGatt, status: Int, newState: Int) {
                if (newState == BluetoothProfile.STATE_CONNECTED && status == BluetoothGatt.GATT_SUCCESS) g.discoverServices()
                else done.countDown()                                    // отказ или разрыв
            }

            override fun onServicesDiscovered(g: BluetoothGatt, status: Int) {
                val ch = g.getService(SERVICE)?.getCharacteristic(CHAR)
                if (status != BluetoothGatt.GATT_SUCCESS || ch == null) { done.countDown(); return }
                val started = if (Build.VERSION.SDK_INT >= 33) {
                    g.writeCharacteristic(ch, data, BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT) == BluetoothStatusCodes.SUCCESS
                } else {
                    ch.writeType = BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT
                    ch.value = data
                    g.writeCharacteristic(ch)
                }
                if (!started) done.countDown()
            }

            override fun onCharacteristicWrite(g: BluetoothGatt, ch: BluetoothGattCharacteristic, status: Int) {
                ok = status == BluetoothGatt.GATT_SUCCESS
                done.countDown()
            }
        }
        val gatt = dev.connectGatt(c, false, cb, BluetoothDevice.TRANSPORT_LE)
        done.await(timeoutMs, TimeUnit.MILLISECONDS)
        gatt.disconnect()
        gatt.close()
        return ok
    }
}
