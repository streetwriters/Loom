/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.fabric

import android.content.Context
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import kotlin.math.max
import kotlin.math.sqrt

/**
 * The device's gravity direction (in g, pointing at the ground in the device's axes, so face up is z = -1), rotation
 * rate (rad/s) and a shake impulse (0 at rest, above 1 for a hard shake), written to the motion channels of
 * the paint feature. Listening starts and stops with the readers.
 */
internal class LoomMotion(context: Context, private val write: (channel: Int, value: Double) -> Unit) :
    SensorEventListener {
  private val manager = context.getSystemService(Context.SENSOR_SERVICE) as SensorManager
  private val gravity = manager.getDefaultSensor(Sensor.TYPE_GRAVITY)
  private val accelerometer = manager.getDefaultSensor(Sensor.TYPE_ACCELEROMETER)
  private val linear = manager.getDefaultSensor(Sensor.TYPE_LINEAR_ACCELERATION)
  private val gyroscope = manager.getDefaultSensor(Sensor.TYPE_GYROSCOPE)
  private var shake = 0.0
  private var running = false
  private val filtered = DoubleArray(3)

  fun start() {
    if (running) {
      return
    }
    running = true
    val delay = SensorManager.SENSOR_DELAY_GAME
    // The gravity sensor is derived; without it the accelerometer is low-passed here.
    (gravity ?: accelerometer)?.let { manager.registerListener(this, it, delay) }
    linear?.let { manager.registerListener(this, it, delay) }
    gyroscope?.let { manager.registerListener(this, it, delay) }
  }

  fun stop() {
    if (!running) {
      return
    }
    running = false
    manager.unregisterListener(this)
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
        if (linear == null) {
          val dx = v[0] - filtered[0]
          val dy = v[1] - filtered[1]
          val dz = v[2] - filtered[2]
          pulse(sqrt(dx * dx + dy * dy + dz * dz).toDouble())
        }
      }
      Sensor.TYPE_LINEAR_ACCELERATION -> pulse(sqrt((v[0] * v[0] + v[1] * v[1] + v[2] * v[2]).toDouble()))
      Sensor.TYPE_GYROSCOPE -> {
        write(3, v[0].toDouble())
        write(4, v[1].toDouble())
        write(5, v[2].toDouble())
      }
    }
  }

  /** Android reports the reaction to gravity; the channels hold the direction of gravity itself. */
  private fun writeGravity(x: Double, y: Double, z: Double) {
    write(0, -x / SensorManager.GRAVITY_EARTH)
    write(1, -y / SensorManager.GRAVITY_EARTH)
    write(2, -z / SensorManager.GRAVITY_EARTH)
  }

  /** A hard move rises at once and falls back over a fraction of a second. */
  private fun pulse(acceleration: Double) {
    shake = max(shake * 0.94, acceleration / 12.0)
    write(6, shake)
  }

  override fun onAccuracyChanged(sensor: Sensor, accuracy: Int) {}
}
