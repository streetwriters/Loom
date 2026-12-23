package com.reactnativeloom.motion

import android.content.Context
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import com.facebook.proguard.annotations.DoNotStrip
import kotlin.math.max
import kotlin.math.sqrt

/**
 * The device's gravity direction (in g, pointing at the ground in the device's axes, so face up is z = -1), rotation
 * rate (rad/s) and a shake impulse (0 at rest, above 1 for a hard shake), written to the source `loom.motion`.
 */
internal object LoomMotionSensors : SensorEventListener {
  @Volatile var context: Context? = null
  private var manager: SensorManager? = null
  private var hasLinear = false
  private var shake = 0.0
  private val filtered = DoubleArray(3)

  /** The channels from `first` on: LoomMotion.h `Channel`. */
  @JvmStatic private external fun nativePublish(first: Int, x: Double, y: Double, z: Double)

  @JvmStatic private external fun nativePublishShake(value: Double)

  /** Native, UI thread: the first reader arrived or the last one left. */
  @JvmStatic
  @DoNotStrip
  private fun run(on: Boolean) {
    if (!on) {
      manager?.unregisterListener(this)
      manager = null
      return
    }
    if (manager != null) {
      return
    }
    val sensors = context?.getSystemService(Context.SENSOR_SERVICE) as? SensorManager ?: return
    manager = sensors
    fun listen(type: Int): Boolean =
        sensors.getDefaultSensor(type)?.let { sensors.registerListener(this, it, SensorManager.SENSOR_DELAY_GAME) } ?: false
    // The gravity sensor is derived; without it the accelerometer is low-passed here.
    if (!listen(Sensor.TYPE_GRAVITY)) {
      listen(Sensor.TYPE_ACCELEROMETER)
    }
    hasLinear = listen(Sensor.TYPE_LINEAR_ACCELERATION)
    listen(Sensor.TYPE_GYROSCOPE)
  }

  override fun onSensorChanged(event: SensorEvent) {
    val v = event.values
    when (event.sensor.type) {
      Sensor.TYPE_GRAVITY -> writeGravity(v[0].toDouble(), v[1].toDouble(), v[2].toDouble())
      Sensor.TYPE_ACCELEROMETER -> {
        for (i in 0 until 3) {
          filtered[i] += (v[i] - filtered[i]) * 0.1
        }
        writeGravity(filtered[0], filtered[1], filtered[2])
        if (!hasLinear) {
          val dx = v[0] - filtered[0]
          val dy = v[1] - filtered[1]
          val dz = v[2] - filtered[2]
          pulse(sqrt(dx * dx + dy * dy + dz * dz).toDouble())
        }
      }
      Sensor.TYPE_LINEAR_ACCELERATION -> pulse(sqrt((v[0] * v[0] + v[1] * v[1] + v[2] * v[2]).toDouble()))
      Sensor.TYPE_GYROSCOPE -> {
        nativePublish(3, v[0].toDouble(), v[1].toDouble(), v[2].toDouble())
      }
    }
  }

  /** Android reports the reaction to gravity; the channels hold the direction of gravity itself. */
  private fun writeGravity(x: Double, y: Double, z: Double) {
    val g = SensorManager.GRAVITY_EARTH
    nativePublish(0, -x / g, -y / g, -z / g)
  }

  /** A hard move rises at once and falls back over a fraction of a second. */
  private fun pulse(acceleration: Double) {
    shake = max(shake * 0.94, acceleration / 12.0)
    nativePublishShake(shake)
  }

  override fun onAccuracyChanged(sensor: Sensor, accuracy: Int) {}
}
