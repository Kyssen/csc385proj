#!/usr/bin/env python3
"""
Simple HTTP Server for STM32 Remote Hazard Monitoring System
Receives sensor data and provides configuration updates
"""

from http.server import HTTPServer, BaseHTTPRequestHandler
import json
from datetime import datetime
import socket

# Global variables to store latest sensor data and config
latest_sensor_data = {
    "timestamp": "No data received yet",
    "device_id": "Unknown",
    "temperature": "N/A",
    "humidity": "N/A", 
    "vibration": "N/A",
    "magnetic_field": "N/A",
    "alert_active": "N/A",
    "last_update": "Never"
}

# Store sensor history for graphing (last 50 readings)
sensor_history = []
MAX_HISTORY = 50

# Shared configuration (used by both API and dashboard)
current_config = {
    "temp_threshold": 25.0,      # °C - Alert if temperature exceeds this (LOWERED FOR TESTING)
    "humidity_threshold": 40.0,  # % - Alert if humidity exceeds this (LOWERED FOR TESTING)
    "vibration_threshold": 0.5,  # g - Alert if vibration exceeds this (LOWERED FOR TESTING)
    "magnetic_threshold": 0.1,   # T - Alert if magnetic field exceeds this (LOWERED FOR TESTING)
    "sampling_frequency": 1.0    # Hz - How often to read sensors
}

class SensorHandler(BaseHTTPRequestHandler):
    def log_message(self, format, *args):
        """Override to reduce spam in console"""
        return  # Disable default HTTP logging
    
    def handle_one_request(self):
        """Override to add global exception handling"""
        try:
            super().handle_one_request()
        except (ConnectionResetError, ConnectionAbortedError, BrokenPipeError) as e:
            print(f"⚠️  Connection error (normal for embedded devices): {type(e).__name__}")
        except Exception as e:
            print(f"❌ Unexpected error handling request: {e}")
            print(f"   Error type: {type(e).__name__}")
    def do_POST(self):
        """Handle POST requests from STM32 - receive sensor data"""
        if self.path == '/api/data':
            try:
                # Read sensor data from STM32
                content_length_str = self.headers.get('Content-Length', '0').strip()
                
                try:
                    content_length = int(content_length_str) if content_length_str else 0
                except ValueError as e:
                    print(f"Error parsing Content-Length: {e}")
                    self.send_error(400, "Invalid Content-Length header")
                    return
                
                if content_length == 0:
                    self.send_error(400, "No data received")
                    return
                    
                post_data = self.rfile.read(content_length)
                
                try:
                    data_str = post_data.decode('utf-8')
                except UnicodeDecodeError as e:
                    print(f"Unicode decode error: {e}")
                    self.send_error(400, "Invalid UTF-8 encoding")
                    return
                
                sensor_data = json.loads(data_str)
                
                # Store latest data globally for web interface
                global latest_sensor_data, sensor_history
                latest_sensor_data = sensor_data.copy()
                latest_sensor_data["last_update"] = datetime.now().strftime('%Y-%m-%d %H:%M:%S')
                
                # Add to history for graphing
                history_entry = {
                    "timestamp": datetime.now().isoformat(),
                    "temperature": sensor_data.get('temperature', 0),
                    "humidity": sensor_data.get('humidity', 0),
                    "vibration": sensor_data.get('vibration', 0),
                    "magnetic_field": sensor_data.get('magnetic_field', 0)
                }
                sensor_history.append(history_entry)
                
                # Keep only last MAX_HISTORY readings
                if len(sensor_history) > MAX_HISTORY:
                    sensor_history = sensor_history[-MAX_HISTORY:]
                
                # Log received sensor data
                timestamp = datetime.now().strftime('%H:%M:%S')
                temp = sensor_data.get('temperature', 'N/A')
                humidity = sensor_data.get('humidity', 'N/A')
                vibration = sensor_data.get('vibration', 'N/A')
                alert_status = sensor_data.get('alert_active', 'N/A')
                
                print(f"[{timestamp}] Data received - Temp: {temp}°C, Humidity: {humidity}%, "
                      f"Vibration: {vibration}g, Alert: {alert_status}")
                

                
                # Send success response to STM32
                response = {
                    "status": "success",
                    "message": "Sensor data received successfully",
                    "timestamp": datetime.now().isoformat()
                }
                
                self.send_response(200)
                self.send_header('Content-Type', 'application/json')
                self.send_header('Access-Control-Allow-Origin', '*')
                self.send_header('Connection', 'close')
                self.end_headers()
                
                try:
                    self.wfile.write(json.dumps(response).encode())
                    self.wfile.flush()
                except (ConnectionAbortedError, BrokenPipeError) as e:
                    print(f"Client disconnected during response: {e}")
                    return
                
            except json.JSONDecodeError as e:
                print(f"JSON decode error: {e}")
                self.send_error(400, "Invalid JSON data")
            except Exception as e:
                print(f"Error processing sensor data: {e}")
                self.send_error(500, "Internal server error")
        else:
            self.send_error(404, "Endpoint not found")
    
    def do_GET(self):
        """Handle GET requests from STM32 - send configuration"""
        if self.path == '/api/config':
            print(f"[{datetime.now().strftime('%H:%M:%S')}] Config request from STM32")
            
            response = json.dumps(current_config, indent=2)
            
            self.send_response(200)
            self.send_header('Content-Type', 'application/json')
            self.send_header('Access-Control-Allow-Origin', '*')
            self.send_header('Connection', 'close')
            self.end_headers()
            
            try:
                self.wfile.write(response.encode())
                self.wfile.flush()
            except (ConnectionAbortedError, BrokenPipeError) as e:
                print(f"Client disconnected during config response: {e}")
                return
                
        elif self.path == '/api/history':
            # Send sensor history for charting
            global sensor_history
            
            self.send_response(200)
            self.send_header('Content-Type', 'application/json')
            self.send_header('Access-Control-Allow-Origin', '*')
            self.send_header('Cache-Control', 'no-cache')
            self.end_headers()
            
            try:
                self.wfile.write(json.dumps(sensor_history).encode())
                self.wfile.flush()
            except (ConnectionAbortedError, BrokenPipeError) as e:
                print(f"Client disconnected during history response: {e}")
                return
            
        elif self.path == '/':
            # Live sensor data dashboard
            global latest_sensor_data
            
            html = f"""
            <!DOCTYPE html>
            <html>
            <head>
                <title>Remote Hazard Monitoring Dashboard</title>
                <meta charset="utf-8">
                <meta http-equiv="refresh" content="5">
                <script src="https://cdn.jsdelivr.net/npm/chart.js"></script>
                <style>
                    body {{ font-family: Arial, sans-serif; margin: 20px; background: #f5f5f5; }}
                    .header {{ background: #2c3e50; color: white; padding: 20px; border-radius: 10px; text-align: center; }}
                    .dashboard {{ display: grid; grid-template-columns: repeat(auto-fit, minmax(250px, 1fr)); gap: 20px; margin: 20px 0; }}
                    .sensor-card {{ background: white; padding: 20px; border-radius: 10px; box-shadow: 0 2px 10px rgba(0,0,0,0.1); }}
                    .sensor-value {{ font-size: 2em; font-weight: bold; color: #3498db; }}
                    .sensor-label {{ color: #7f8c8d; margin-bottom: 10px; }}
                    .status {{ background: white; padding: 20px; border-radius: 10px; margin: 20px 0; }}
                    .alert {{ background: #e74c3c; color: white; }}
                    .normal {{ background: #27ae60; color: white; }}
                    .config {{ background: white; padding: 20px; border-radius: 10px; margin: 20px 0; }}
                    .info {{ background: #34495e; color: white; padding: 15px; border-radius: 5px; margin: 10px 0; }}
                </style>
            </head>
            <body>
                <div class="header">
                    <h1>🛡️ Remote Hazard Monitoring System</h1>
                    <p>Real-time environmental monitoring dashboard</p>
                </div>
                
                <div class="dashboard">
                    <div class="sensor-card">
                        <div class="sensor-label">🌡️ Temperature</div>
                        <div class="sensor-value">{latest_sensor_data.get('temperature', 'N/A')}°C</div>
                    </div>
                    
                    <div class="sensor-card">
                        <div class="sensor-label">💧 Humidity</div>
                        <div class="sensor-value">{latest_sensor_data.get('humidity', 'N/A')}%</div>
                    </div>
                    
                    <div class="sensor-card">
                        <div class="sensor-label">📳 Vibration</div>
                        <div class="sensor-value">{latest_sensor_data.get('vibration', 'N/A')}g</div>
                    </div>
                    
                    <div class="sensor-card">
                        <div class="sensor-label">🧲 Magnetic Field</div>
                        <div class="sensor-value">{latest_sensor_data.get('magnetic_field', 'N/A')}T</div>
                    </div>
                </div>
                
                <div style="background: white; padding: 20px; border-radius: 10px; margin: 20px 0;">
                    <h3>📈 Sensor History (Live Charts)</h3>
                    <div style="display: grid; grid-template-columns: 1fr 1fr; gap: 20px; margin-top: 20px;">
                        <div style="height: 300px;">
                            <h4 style="margin-bottom: 10px; color: #e74c3c;">🌡️ Temperature (°C)</h4>
                            <div style="height: 250px; position: relative;">
                                <canvas id="tempChart"></canvas>
                            </div>
                        </div>
                        <div style="height: 300px;">
                            <h4 style="margin-bottom: 10px; color: #3498db;">💧 Humidity (%)</h4>
                            <div style="height: 250px; position: relative;">
                                <canvas id="humidityChart"></canvas>
                            </div>
                        </div>
                        <div style="height: 300px;">
                            <h4 style="margin-bottom: 10px; color: #f39c12;">📳 Vibration (g)</h4>
                            <div style="height: 250px; position: relative;">
                                <canvas id="vibrationChart"></canvas>
                            </div>
                        </div>
                        <div style="height: 300px;">
                            <h4 style="margin-bottom: 10px; color: #27ae60;">🧲 Magnetic Field (T)</h4>
                            <div style="height: 250px; position: relative;">
                                <canvas id="magneticChart"></canvas>
                            </div>
                        </div>
                    </div>
                </div>
                
                <div class="status {'alert' if str(latest_sensor_data.get('alert_active', 'false')).lower() in ['true', '1', 'yes'] else 'normal'}">
                    <h3>⚠️ Alert Status: {'ACTIVE' if str(latest_sensor_data.get('alert_active', 'false')).lower() in ['true', '1', 'yes'] else 'NORMAL'}</h3>
                </div>
                
                <div class="config">
                    <h3>⚙️ Current Configuration</h3>
                    <p><strong>Temperature Limit:</strong> {current_config['temp_threshold']}°C</p>
                    <p><strong>Humidity Limit:</strong> {current_config['humidity_threshold']}%</p>
                    <p><strong>Vibration Limit:</strong> {current_config['vibration_threshold']}g</p>
                    <p><strong>Magnetic Limit:</strong> {current_config['magnetic_threshold']}T</p>
                    <p><strong>Sampling Rate:</strong> {current_config['sampling_frequency']} Hz</p>
                </div>
                
                <div class="info">
                    <h4>📊 System Information</h4>
                    <p><strong>Device ID:</strong> {latest_sensor_data.get('device_id', 'Unknown')}</p>
                    <p><strong>Last Update:</strong> {latest_sensor_data.get('last_update', 'Never')}</p>
                    <p><strong>Server Time:</strong> {datetime.now().strftime('%Y-%m-%d %H:%M:%S')}</p>
                    <p><strong>Auto-refresh:</strong> Every 5 seconds</p>
                </div>
                
                <div class="info">
                    <h4>🔗 API Endpoints</h4>
                    <p><strong>Data:</strong> POST /api/data (receive sensor readings)</p>
                    <p><strong>Config:</strong> GET /api/config (send configuration to STM32)</p>
                </div>
                
                <script>
                // Chart configuration template
                function createChartConfig(label, color, unit) {{
                    return {{
                        type: 'line',
                        data: {{
                            labels: [],
                            datasets: [{{
                                label: label,
                                data: [],
                                borderColor: color,
                                backgroundColor: color.replace('rgb', 'rgba').replace(')', ', 0.1)'),
                                tension: 0.1,
                                fill: true,
                                pointRadius: 2,
                                pointHoverRadius: 4,
                                borderWidth: 2
                            }}]
                        }},
                        options: {{
                            responsive: true,
                            maintainAspectRatio: false,
                            interaction: {{
                                intersect: false,
                            }},
                            scales: {{
                                x: {{
                                    display: true,
                                    grid: {{
                                        display: false
                                    }},
                                    ticks: {{
                                        maxTicksLimit: 8,
                                        fontSize: 10
                                    }}
                                }},
                                y: {{
                                    display: true,
                                    title: {{
                                        display: true,
                                        text: unit,
                                        font: {{
                                            size: 12
                                        }}
                                    }},
                                    grid: {{
                                        color: 'rgba(0,0,0,0.1)'
                                    }}
                                }}
                            }},
                            plugins: {{
                                legend: {{
                                    display: false
                                }}
                            }}
                        }}
                    }};
                }}
                
                // Initialize 4 separate charts
                const tempChart = new Chart(document.getElementById('tempChart').getContext('2d'), 
                    createChartConfig('Temperature', 'rgb(231, 76, 60)', '°C'));
                    
                const humidityChart = new Chart(document.getElementById('humidityChart').getContext('2d'), 
                    createChartConfig('Humidity', 'rgb(52, 152, 219)', '%'));
                    
                const vibrationChart = new Chart(document.getElementById('vibrationChart').getContext('2d'), 
                    createChartConfig('Vibration', 'rgb(243, 156, 18)', 'g'));
                    
                const magneticChart = new Chart(document.getElementById('magneticChart').getContext('2d'), 
                    createChartConfig('Magnetic Field', 'rgb(39, 174, 96)', 'T'));
                
                // Load historical data
                fetch('/api/history')
                    .then(response => response.json())
                    .then(data => {{
                        updateAllCharts(data);
                    }})
                    .catch(error => console.error('Error loading chart data:', error));
                
                function updateAllCharts(historyData) {{
                    const labels = historyData.map(entry => {{
                        const date = new Date(entry.timestamp);
                        return date.toLocaleTimeString();
                    }});
                    
                    // Update temperature chart
                    tempChart.data.labels = labels;
                    tempChart.data.datasets[0].data = historyData.map(entry => entry.temperature);
                    tempChart.update('none');
                    
                    // Update humidity chart
                    humidityChart.data.labels = labels;
                    humidityChart.data.datasets[0].data = historyData.map(entry => entry.humidity);
                    humidityChart.update('none');
                    
                    // Update vibration chart
                    vibrationChart.data.labels = labels;
                    vibrationChart.data.datasets[0].data = historyData.map(entry => entry.vibration);
                    vibrationChart.update('none');
                    
                    // Update magnetic chart
                    magneticChart.data.labels = labels;
                    magneticChart.data.datasets[0].data = historyData.map(entry => entry.magnetic_field);
                    magneticChart.update('none');
                }}
                
                // Auto-refresh chart data every 10 seconds
                setInterval(() => {{
                    fetch('/api/history')
                        .then(response => response.json())
                        .then(data => {{
                            updateAllCharts(data);
                        }})
                        .catch(error => console.error('Error updating charts:', error));
                }}, 10000);
                </script>
            </body>
            </html>
            """
            
            self.send_response(200)
            self.send_header('Content-Type', 'text/html; charset=utf-8')
            self.send_header('Cache-Control', 'no-cache')
            self.end_headers()
            self.wfile.write(html.encode('utf-8'))
        else:
            self.send_error(404, "Page not found")
    
    def log_message(self, format, *args):
        """Override to reduce verbose logging"""
        pass  # Suppress default HTTP request logging

def get_local_ip():
    """Get the local IP address"""
    try:
        # Connect to a remote server to determine local IP
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("8.8.8.8", 80))
        local_ip = s.getsockname()[0]
        s.close()
        return local_ip
    except:
        return "localhost"

if __name__ == '__main__':
    HOST = '0.0.0.0'  # Listen on all interfaces
    PORT = 8080
    
    server = HTTPServer((HOST, PORT), SensorHandler)
    local_ip = get_local_ip()
    
    print("=" * 60)
    print("    STM32 Remote Hazard Monitoring Server")  
    print("=" * 60)
    print(f"Server running on:")
    print(f"   Local:    http://localhost:{PORT}")
    print(f"   Network:  http://{local_ip}:{PORT}")
    print(f"")
    print(f"API Endpoints:")
    print(f"   POST /api/data   - Receive sensor data")
    print(f"   GET  /api/config - Send configuration")
    print(f"   GET  /api/history - Sensor history")
    print(f"")
    print("Open http://localhost:8080 for dashboard")
    print("Press Ctrl+C to stop")
    print("-" * 60)
    
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\n\nServer stopped by user")
        server.server_close() 