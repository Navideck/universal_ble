package com.navideck.universal_ble

import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothManager
import android.content.Context
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertNull
import org.mockito.ArgumentMatchers.any
import org.mockito.Mockito

/*
 * connect() must reject a radio that is off with BLUETOOTH_NOT_ENABLED instead
 * of letting connectGatt() return null and dereferencing it (#374).
 */
internal class ConnectAvailabilityTest {
    private val deviceAddress = "AA:BB:CC:DD:EE:FF"

    private fun connectWith(isEnabled: Boolean, gatt: android.bluetooth.BluetoothGatt?): Pair<UniversalBlePlugin, BluetoothDevice> {
        val plugin = pluginWithInlineLooper()
        val device = Mockito.mock(BluetoothDevice::class.java)
        Mockito.`when`(device.address).thenReturn(deviceAddress)
        Mockito.`when`(
            device.connectGatt(
                Mockito.any(Context::class.java),
                Mockito.anyBoolean(),
                Mockito.any(BluetoothGattCallback::class.java),
            )
        ).thenReturn(gatt)
        val adapter = Mockito.mock(BluetoothAdapter::class.java)
        Mockito.`when`(adapter.isEnabled).thenReturn(isEnabled)
        Mockito.`when`(adapter.getRemoteDevice(deviceAddress)).thenReturn(device)
        val manager = Mockito.mock(BluetoothManager::class.java)
        Mockito.`when`(manager.adapter).thenReturn(adapter)
        plugin.setField("bluetoothManager", manager)
        plugin.setField("context", Mockito.mock(Context::class.java))
        return plugin to device
    }

    @Test
    fun disabledAdapterRejectsConnectBeforeDialling() {
        val (plugin, device) = connectWith(isEnabled = false, gatt = mockGatt(deviceAddress))

        val error = assertFailsWith<FlutterError> {
            plugin.connect(deviceAddress, null, null)
        }

        assertEquals(
            UniversalBleErrorCode.BLUETOOTH_NOT_ENABLED.raw.toString(),
            error.code,
        )
        Mockito.verify(device, Mockito.never()).connectGatt(
            any(Context::class.java),
            any(Boolean::class.java),
            any(BluetoothGattCallback::class.java),
        )
        assertNull(plugin.gattRegistry().find(deviceAddress))
    }

    @Test
    fun nullConnectGattReportsBluetoothNotEnabled() {
        val (plugin, _) = connectWith(isEnabled = true, gatt = null)

        val error = assertFailsWith<FlutterError> {
            plugin.connect(deviceAddress, null, null)
        }

        assertEquals(
            UniversalBleErrorCode.BLUETOOTH_NOT_ENABLED.raw.toString(),
            error.code,
        )
        assertNull(plugin.gattRegistry().find(deviceAddress))
    }
}
