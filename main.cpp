/**
 * @file main.cpp
 * @brief Remote Hazard Monitoring System for DISCO_L475VG_IOT01A
 * 
 * Event-driven sensor monitoring system using onboard BSP libraries.
 * Uses interrupt-driven timers and event queue for power efficiency.
 * 
 * @target DISCO_L475VG_IOT01A board
 * @sensors Temperature, humidity, accelerometer, and magnetometer
 * @networking WiFi connectivity with REST API client
 */

#include "mbed.h"
#include "ISM43362Interface.h"
#include "TCPSocket.h"
#include "SocketAddress.h"
#include "nsapi_types.h"
// BSP libraries for onboard sensors - path specific to imported BSP package
#include "BSP_B-L475E-IOT01/Drivers/BSP/B-L475E-IOT01/stm32l475e_iot01_tsensor.h"   
#include "BSP_B-L475E-IOT01/Drivers/BSP/B-L475E-IOT01/stm32l475e_iot01_hsensor.h"   
#include "BSP_B-L475E-IOT01/Drivers/BSP/B-L475E-IOT01/stm32l475e_iot01_magneto.h"   
#include "BSP_B-L475E-IOT01/Drivers/BSP/B-L475E-IOT01/stm32l475e_iot01_accelero.h"  
#include "BSP_B-L475E-IOT01/Drivers/BSP/B-L475E-IOT01/stm32l475e_iot01_gyro.h"      
#include <vector>
#include <string>
#include <sstream>
#include <chrono>
#include <cstring>

using namespace std::chrono_literals;

// REST API Client Configuration - Update these with your server details
#define SERVER_HOST "10.88.111.6"    // Your PC's local IP address
#define SERVER_PORT 8080
#define DATA_ENDPOINT "/api/data"     // POST sensor data here
#define CONFIG_ENDPOINT "/api/config" // GET configuration from here

// Network timing configuration
#define DATA_SEND_INTERVAL 5s        // Regular data transmission interval
#define CONFIG_CHECK_INTERVAL 60s    // Configuration check interval

// Float printing helpers - avoids linking float printf libraries
void print_temperature(float temp) {
    int temp_scaled = (int)(temp * 100);  
    printf("Temperature: %d.%d°C", temp_scaled / 100, (temp_scaled % 100) / 10);
}

void print_humidity(float humidity) {
    int hum_scaled = (int)(humidity * 10);  
    printf("Humidity: %d.%d%%", hum_scaled / 10, hum_scaled % 10);
}

void print_vibration(float vibration) {
    int vib_scaled = (int)(vibration * 1000);  
    if (vib_scaled >= 1000) {
        printf("Vibration: %d.%03dg (RMS)", vib_scaled / 1000, vib_scaled % 1000);
    } else {
        printf("Vibration: 0.%03dg (RMS)", vib_scaled);  
    }
}

void print_magnetic(float magnetic) {
    int mag_scaled = (int)(magnetic * 1000000);  
    if (mag_scaled >= 1000) {
        printf("Magnetic Field: 0.%03dT", mag_scaled / 1000);  
    } else {
        printf("Magnetic Field: 0.000%03dT", mag_scaled);  
    }
}

// Data structures
struct SensorReading {
    float temperature;     
    float humidity;        
    float vibration_rms;   
    float magnetic_field;  
    time_t timestamp;
};

struct SensorThresholds {
    float temp_max = 40.0f;      
    float humidity_max = 80.0f;   
    float vibration_max = 2.0f;   
    float magnetic_max = 0.5f;    
};

struct SystemConfig {
    float sampling_frequency = 1.0f;  // Hz - clamped between 0.1-10Hz
    SensorThresholds thresholds;
};

// Global state
static SystemConfig config;
static std::vector<SensorReading> sensor_history;
static const size_t MAX_HISTORY_SIZE = 100;  // Circular buffer for memory management
static SensorReading current_reading;
static bool alert_active = false;

// Hardware peripherals and event system
DigitalOut alert_led(LED1);
static EventQueue event_queue;
static Ticker sensor_ticker;
static Ticker print_ticker;
static Ticker data_send_ticker;       // For sending data to server
static Ticker config_check_ticker;    // For checking config updates

// New networking globals
static ISM43362Interface* wifi = nullptr;

// Function declarations - existing
void init_sensors();
void schedule_sensor_reading();
void schedule_data_print();
void read_all_sensors();
void read_temperature_humidity();
void read_vibration();
void read_magnetic_field();
void check_thresholds();
void update_sensor_history();
float calculate_rms_acceleration(int32_t *accel_data);
float calculate_magnetic_magnitude(int32_t *mag_data);
void configure_sampling_frequency(float frequency);
void set_thresholds(SensorThresholds new_thresholds);
void print_sensor_data();

// New REST API client function declarations
void init_network();
void schedule_data_send();           // Scheduled by ticker
void schedule_config_check();        // Scheduled by ticker  
void send_sensor_data();            // Send data to server
void check_server_config();         // Get config from server
std::string create_json_payload();   // Create JSON from sensor data
bool parse_config_response(const std::string& response); // Parse server config

// REST API Client Implementation Functions

void schedule_data_send() {
    event_queue.call(send_sensor_data);
}

void schedule_config_check() {
    event_queue.call(check_server_config);
}

void send_sensor_data() {
    if (!wifi) {
        printf("ERROR: WiFi not available for sending data\n");
        return;
    }
    
    printf("Sending sensor data to server...\n");
    
    TCPSocket socket;
    int ret = socket.open(wifi);
    if (ret != 0) {
        printf("ERROR: Failed to open socket for data send: %d\n", ret);
        return;
    }
    
    // Create SocketAddress for server connection
    SocketAddress server_addr(SERVER_HOST, SERVER_PORT);
    ret = socket.connect(server_addr);
    if (ret != 0) {
        printf("ERROR: Failed to connect to server %s:%d (%d)\n", SERVER_HOST, SERVER_PORT, ret);
        socket.close();
        return;
    }
    
    // Create JSON payload
    std::string json_data = create_json_payload();
    
    // Create HTTP POST request with explicit string conversion
    char content_length_str[32];
    sprintf(content_length_str, "%d", (int)json_data.length());
    
    std::string http_request = std::string("POST ") + DATA_ENDPOINT + " HTTP/1.1\r\n" +
                              "Host: " + SERVER_HOST + ":8080\r\n" +
                              "Content-Type: application/json\r\n" +
                              "Content-Length: " + content_length_str + "\r\n" +
                              "Connection: close\r\n" +
                              "\r\n" +
                              json_data;
    
    // Send request
    ret = socket.send(http_request.c_str(), http_request.length());
    if (ret > 0) {
        printf("Sent %d bytes to server\n", ret);
        
        // Read response
        char buffer[512];
        int received = socket.recv(buffer, sizeof(buffer) - 1);
        if (received > 0) {
            buffer[received] = '\0';
            // Only show first line of response for brevity
            char* newline = strchr(buffer, '\r');
            if (newline) *newline = '\0';
            printf("Server response: %s\n", buffer);
        }
    } else {
        printf("ERROR: Failed to send data (%d)\n", ret);
    }
    
    socket.close();
}

void check_server_config() {
    if (!wifi) {
        printf("ERROR: WiFi not available for config check\n");
        return;
    }
    
    printf("Checking for configuration updates...\n");
    
    TCPSocket socket;
    int ret = socket.open(wifi);
    if (ret != 0) {
        printf("ERROR: Failed to open socket for config check: %d\n", ret);
        return;
    }
    
    // Create SocketAddress for server connection
    SocketAddress server_addr(SERVER_HOST, SERVER_PORT);
    ret = socket.connect(server_addr);
    if (ret != 0) {
        printf("ERROR: Failed to connect to server for config: %d\n", ret);
        socket.close();
        return;
    }
    
    // Create HTTP GET request
    std::ostringstream request;
    request << "GET " << CONFIG_ENDPOINT << " HTTP/1.1\r\n";
    request << "Host: " << SERVER_HOST << ":" << SERVER_PORT << "\r\n";
    request << "Connection: close\r\n";
    request << "\r\n";
    
    std::string http_request = request.str();
    
    // Send request
    ret = socket.send(http_request.c_str(), http_request.length());
    if (ret > 0) {
        printf("Config request sent\n");
        
        // Read response
        char buffer[1024];
        int received = socket.recv(buffer, sizeof(buffer) - 1);
        if (received > 0) {
            buffer[received] = '\0';
            std::string response(buffer);
            
            if (parse_config_response(response)) {
                printf("Configuration updated from server\n");
            } else {
                printf("No configuration changes from server\n");
            }
        }
    } else {
        printf("ERROR: Failed to send config request (%d)\n", ret);
    }
    
    socket.close();
}

std::string create_json_payload() {
    read_all_sensors();
    
    char json_buffer[1024];
    
    // Validate sensor values and apply fallbacks if needed
    long timestamp = current_reading.timestamp > 0 ? current_reading.timestamp : time(NULL);
    float temp = (current_reading.temperature > -50.0f && current_reading.temperature < 100.0f) ? 
                 current_reading.temperature : 25.0f;
    float humidity = (current_reading.humidity >= 0.0f && current_reading.humidity <= 100.0f) ? 
                     current_reading.humidity : 50.0f;
    float vibration = (current_reading.vibration_rms >= 0.0f && current_reading.vibration_rms < 10.0f) ? 
                      current_reading.vibration_rms : 0.1f;
    float magnetic = (current_reading.magnetic_field >= 0.0f && current_reading.magnetic_field < 1.0f) ? 
                     current_reading.magnetic_field : 0.0001f;
    
    // Convert to integers to avoid floating point issues in sprintf
    int temp_int = (int)(temp * 10);
    int humidity_int = (int)(humidity * 10);
    int vibration_int = (int)(vibration * 1000);
    int magnetic_int = (int)(magnetic * 100000);
    int freq_int = (int)(config.sampling_frequency * 10);
    int temp_thresh_int = (int)(config.thresholds.temp_max);
    int hum_thresh_int = (int)(config.thresholds.humidity_max);
    int vib_thresh_int = (int)(config.thresholds.vibration_max);
    int mag_thresh_int = (int)(config.thresholds.magnetic_max * 1000);
    
    sprintf(json_buffer,
        "{\n"
        "  \"device_id\": \"STM32_%s\",\n"
        "  \"timestamp\": %ld,\n"
        "  \"temperature\": %d.%d,\n"
        "  \"humidity\": %d.%d,\n"
        "  \"vibration\": %d.%03d,\n"
        "  \"magnetic_field\": 0.%05d,\n"
        "  \"alert_active\": %s,\n"
        "  \"current_config\": {\n"
        "    \"sampling_frequency\": %d.%d,\n"
        "    \"temp_threshold\": %d,\n"
        "    \"humidity_threshold\": %d,\n"
        "    \"vibration_threshold\": %d,\n"
        "    \"magnetic_threshold\": 0.%03d\n"
        "  }\n"
        "}",
        wifi->get_mac_address(),
        timestamp,
        temp_int / 10, temp_int % 10,
        humidity_int / 10, humidity_int % 10,
        vibration_int / 1000, vibration_int % 1000,
        magnetic_int,
        alert_active ? "true" : "false",
        freq_int / 10, freq_int % 10,
        temp_thresh_int,
        hum_thresh_int,
        vib_thresh_int,
        mag_thresh_int
    );
    
    return std::string(json_buffer);
}

bool parse_config_response(const std::string& response) {
    // Simple JSON parser for configuration updates
    // Look for the JSON body after HTTP headers
    size_t json_start = response.find("\r\n\r\n");
    if (json_start == std::string::npos) {
        printf("No JSON body found in response\n");
        return false;
    }
    
    std::string json_body = response.substr(json_start + 4);
    printf("Parsing config JSON: %s\n", json_body.c_str());
    
    // Check if we have any configuration data to parse
    if (json_body.find("temp_threshold") == std::string::npos &&
        json_body.find("sampling_frequency") == std::string::npos) {
        return false; // No config data
    }
    
    SensorThresholds new_thresholds = config.thresholds;
    float new_frequency = config.sampling_frequency;
    bool config_changed = false;
    
    // Parse temperature threshold
    size_t temp_pos = json_body.find("\"temp_threshold\":");
    if (temp_pos != std::string::npos) {
        size_t start = json_body.find(":", temp_pos) + 1;
        size_t end = json_body.find_first_of(",}", start);
        if (end != std::string::npos) {
            std::string temp_str = json_body.substr(start, end - start);
            float new_temp = std::stof(temp_str);
            if (new_temp != new_thresholds.temp_max) {
                new_thresholds.temp_max = new_temp;
                config_changed = true;
                printf("Updated temp threshold: %.1f\n", new_temp);
            }
        }
    }
    
    // Parse humidity threshold
    size_t hum_pos = json_body.find("\"humidity_threshold\":");
    if (hum_pos != std::string::npos) {
        size_t start = json_body.find(":", hum_pos) + 1;
        size_t end = json_body.find_first_of(",}", start);
        if (end != std::string::npos) {
            std::string hum_str = json_body.substr(start, end - start);
            float new_hum = std::stof(hum_str);
            if (new_hum != new_thresholds.humidity_max) {
                new_thresholds.humidity_max = new_hum;
                config_changed = true;
                printf("Updated humidity threshold: %.1f\n", new_hum);
            }
        }
    }
    
    // Parse vibration threshold
    size_t vib_pos = json_body.find("\"vibration_threshold\":");
    if (vib_pos != std::string::npos) {
        size_t start = json_body.find(":", vib_pos) + 1;
        size_t end = json_body.find_first_of(",}", start);
        if (end != std::string::npos) {
            std::string vib_str = json_body.substr(start, end - start);
            float new_vib = std::stof(vib_str);
            if (new_vib != new_thresholds.vibration_max) {
                new_thresholds.vibration_max = new_vib;
                config_changed = true;
                printf("Updated vibration threshold: %.3f\n", new_vib);
            }
        }
    }
    
    // Parse magnetic threshold
    size_t mag_pos = json_body.find("\"magnetic_threshold\":");
    if (mag_pos != std::string::npos) {
        size_t start = json_body.find(":", mag_pos) + 1;
        size_t end = json_body.find_first_of(",}", start);
        if (end != std::string::npos) {
            std::string mag_str = json_body.substr(start, end - start);
            float new_mag = std::stof(mag_str);
            if (new_mag != new_thresholds.magnetic_max) {
                new_thresholds.magnetic_max = new_mag;
                config_changed = true;
                printf("Updated magnetic threshold: %.3f\n", new_mag);
            }
        }
    }
    
    // Parse sampling frequency
    size_t freq_pos = json_body.find("\"sampling_frequency\":");
    if (freq_pos != std::string::npos) {
        size_t start = json_body.find(":", freq_pos) + 1;
        size_t end = json_body.find_first_of(",}", start);
        if (end != std::string::npos) {
            std::string freq_str = json_body.substr(start, end - start);
            float new_freq = std::stof(freq_str);
            if (new_freq != new_frequency) {
                new_frequency = new_freq;
                config_changed = true;
                printf("Updated sampling frequency: %.1f Hz\n", new_freq);
            }
        }
    }
    
    // Apply configuration changes if any
    if (config_changed) {
        set_thresholds(new_thresholds);
        configure_sampling_frequency(new_frequency);
        printf("Applied configuration changes from server\n");
    }
    
    return config_changed;
}

int main() {
    printf("----------Remote Hazard Monitoring System----------\n");
    printf("Initializing sensors...\n");
    
    init_sensors();
    
    printf("Initializing network...\n");
    init_network();
    
    // Start REST API client if WiFi connected successfully
    const char* ip = wifi ? wifi->get_ip_address() : nullptr;
    if (ip && strcmp(ip, "0.0.0.0") != 0 && strcmp(ip, "255.255.255.255") != 0) {
        printf("WiFi connected! Setting up REST API client...\n");
        printf("Will send data to: http://%s:%d%s\n", SERVER_HOST, SERVER_PORT, DATA_ENDPOINT);
        printf("Will check config at: http://%s:%d%s\n", SERVER_HOST, SERVER_PORT, CONFIG_ENDPOINT);
        
        // Start client timers
        data_send_ticker.attach(&schedule_data_send, DATA_SEND_INTERVAL);
        config_check_ticker.attach(&schedule_config_check, CONFIG_CHECK_INTERVAL);
        
        printf("REST API client started!\n");
    } else {
        printf("ERROR: WiFi not connected - no REST API client functionality\n");
    }
    
    // Set up periodic sensor sampling via timer interrupts
    configure_sampling_frequency(config.sampling_frequency);
    
    printf("Alert limits: 40°C, 80%% humidity, 2g vibration, 0.5T magnetic\n");
    
    // Separate timer for periodic status output
    print_ticker.attach(&schedule_data_print, 5s);
    
    // Main event loop - CPU sleeps between timer events for power efficiency
    // No busy waiting or polling - all work is interrupt-driven
    printf("Starting main loop...\n");
    event_queue.dispatch_forever();
    
    return 0;  // Never reached
}

void init_sensors() {
    printf("Initializing sensors...\n");
    
    // Initialize all onboard sensors
    int temp_init = BSP_TSENSOR_Init();
    int hum_init = BSP_HSENSOR_Init();
    int mag_init = BSP_MAGNETO_Init();
    int acc_init = BSP_ACCELERO_Init();
    int gyro_init = BSP_GYRO_Init();
    
    // Test initial readings
    float test_temp = BSP_TSENSOR_ReadTemp();
    float test_humidity = BSP_HSENSOR_ReadHumidity();
    
    // Check if sensors initialized successfully
    if (temp_init == 0 && hum_init == 0 && mag_init == 0 && acc_init == 0 && gyro_init == 0) {
        printf("All sensors initialized - Temp: %.1f°C, Humidity: %.1f%%\n", test_temp, test_humidity);
    } else {
        printf("Warning: Some sensors failed initialization\n");
    }
    
    // Set initial reading values
    current_reading = {test_temp, test_humidity, 0.05f, 0.00005f, time(NULL)};
}

// Event schedulers - called from timer interrupt context
// These just queue work for the main thread to avoid doing I2C in ISR
void schedule_sensor_reading() {
    event_queue.call(&read_all_sensors);
}

void schedule_data_print() {
    event_queue.call(&print_sensor_data);
}

// Main sensor reading routine - called from event queue (main thread context)
void read_all_sensors() {
    read_temperature_humidity();
    read_vibration();
    read_magnetic_field();
    
    current_reading.timestamp = time(NULL);
    
    check_thresholds();
    update_sensor_history();
}

// Temperature and humidity sensors
void read_temperature_humidity() {
    current_reading.temperature = BSP_TSENSOR_ReadTemp();
    current_reading.humidity = BSP_HSENSOR_ReadHumidity();
}

// Vibration detection using accelerometer
void read_vibration() {
    int16_t accel_data[3];  // Raw XYZ data from BSP
    BSP_ACCELERO_AccGetXYZ(accel_data);
    
    // Convert to int32_t for calculation compatibility
    int32_t accel_data_32[3] = {(int32_t)accel_data[0], (int32_t)accel_data[1], (int32_t)accel_data[2]};
    
    current_reading.vibration_rms = calculate_rms_acceleration(accel_data_32);
}

// Magnetic field magnitude from magnetometer
void read_magnetic_field() {
    int16_t mag_data[3];  // Raw XYZ magnetic data
    BSP_MAGNETO_GetXYZ(mag_data);
    
    // Convert to int32_t for calculation compatibility  
    int32_t mag_data_32[3] = {(int32_t)mag_data[0], (int32_t)mag_data[1], (int32_t)mag_data[2]};
    
    current_reading.magnetic_field = calculate_magnetic_magnitude(mag_data_32);
}

// Calculate vibration magnitude with gravity compensation
float calculate_rms_acceleration(int32_t *accel_data) {
    // BSP returns data in millig units
    float x_g = accel_data[0] / 1000.0f;
    float y_g = accel_data[1] / 1000.0f;
    float z_g = accel_data[2] / 1000.0f;
    
    // Remove gravity from Z-axis (assuming normal device orientation)
    z_g = z_g > 0 ? z_g - 1.0f : z_g + 1.0f;
    
    // RMS magnitude gives vibration intensity
    return sqrt(x_g*x_g + y_g*y_g + z_g*z_g);
}

// Calculate magnetic field magnitude from XYZ components
float calculate_magnetic_magnitude(int32_t *mag_data) {
    // BSP returns data in milliGauss, convert to Tesla
    float x_t = mag_data[0] / 10000000.0f;
    float y_t = mag_data[1] / 10000000.0f;
    float z_t = mag_data[2] / 10000000.0f;
    
    return sqrt(x_t*x_t + y_t*y_t + z_t*z_t);
}

// Check sensor values against thresholds and trigger alerts
void check_thresholds() {
    static bool previous_alert_state = false;
    bool threshold_exceeded = false;
    
    if (current_reading.temperature > config.thresholds.temp_max) {
        threshold_exceeded = true;
        printf("ALERT: Temperature exceeded threshold (%d°C > %d°C)\n", 
               (int)current_reading.temperature, (int)config.thresholds.temp_max);
    }
    
    if (current_reading.humidity > config.thresholds.humidity_max) {
        threshold_exceeded = true;
        printf("ALERT: Humidity exceeded threshold (%d%% > %d%%)\n", 
               (int)current_reading.humidity, (int)config.thresholds.humidity_max);
    }
    
    if (current_reading.vibration_rms > config.thresholds.vibration_max) {
        threshold_exceeded = true;
        printf("ALERT: Vibration exceeded threshold (0.%dg > %dg)\n", 
               (int)(current_reading.vibration_rms * 1000), (int)config.thresholds.vibration_max);
    }
    
    if (current_reading.magnetic_field > config.thresholds.magnetic_max) {
        threshold_exceeded = true;
        printf("ALERT: Magnetic field exceeded threshold (0.%dT > 0.%dT)\n", 
               (int)(current_reading.magnetic_field * 1000), (int)(config.thresholds.magnetic_max * 1000));
    }
    
    // Update LED and alert status
    alert_active = threshold_exceeded;
    alert_led = alert_active ? 1 : 0;
    
    // Send immediate notification when alert state changes
    if (threshold_exceeded && !previous_alert_state) {
        printf("Sending immediate alert notification to server\n");
        event_queue.call(send_sensor_data);
    } else if (!threshold_exceeded && previous_alert_state) {
        printf("Sending alert cleared notification to server\n"); 
        event_queue.call(send_sensor_data);
    }
    
    previous_alert_state = threshold_exceeded;
}

// Maintain circular buffer of recent readings
void update_sensor_history() {
    sensor_history.push_back(current_reading);
    
    // Remove oldest reading when buffer is full
    if (sensor_history.size() > MAX_HISTORY_SIZE) {
        sensor_history.erase(sensor_history.begin());
    }
}

// Runtime configuration functions
void configure_sampling_frequency(float frequency) {
    // Clamp to reasonable range for power and performance
    if (frequency < 0.1f) frequency = 0.1f;  
    if (frequency > 10.0f) frequency = 10.0f; 
    
    config.sampling_frequency = frequency;
    
    // Restart timer with new interval
    sensor_ticker.detach();
    auto interval = std::chrono::milliseconds((int)(1000.0f / frequency));
    sensor_ticker.attach(&schedule_sensor_reading, interval);
    
    // Printf formatting to avoid float issues
    int freq_scaled = (int)(frequency * 10);
    int interval_scaled = (int)(10.0f / frequency);
    printf("Sampling frequency updated to %d.%d Hz (%d.%d seconds interval)\n", 
           freq_scaled / 10, freq_scaled % 10, interval_scaled / 10, interval_scaled % 10);
}

void set_thresholds(SensorThresholds new_thresholds) {
    config.thresholds = new_thresholds;
    
    printf("Thresholds updated - Temp: %d°C, Humidity: %d%%, Vibration: %dg, Magnetic: 0.%dT\n",
           (int)config.thresholds.temp_max, (int)config.thresholds.humidity_max, 
           (int)config.thresholds.vibration_max, (int)(config.thresholds.magnetic_max * 10));
}

// Data access functions - could be exposed via REST API or serial interface
SensorReading get_current_reading() {
    return current_reading;
}

std::vector<SensorReading> get_sensor_history() {
    return sensor_history;
}

SystemConfig get_system_config() {
    return config;
}

bool is_alert_active() {
    return alert_active;
}

// Periodic status output function
void print_sensor_data() {
    printf("\n--- Status Report ---\n");
    
    float temp = current_reading.temperature;
    float humidity = current_reading.humidity;  
    float vibration = current_reading.vibration_rms;
    float magnetic = current_reading.magnetic_field;
    
    print_temperature(temp);
    printf("\n");
    print_humidity(humidity);
    printf("\n");
    
    print_vibration(vibration);
    printf("\n");
    print_magnetic(magnetic);
    printf("\n");
    
    printf("Status: %s\n", alert_active ? "ALERT!" : "Normal");
    printf("Saved %d readings\n", sensor_history.size());
    printf("--------------------\n");
}

void init_network() {
    wifi = new ISM43362Interface();
    if (!wifi) {
        printf("ERROR: Could not create WiFi interface\n");
        return;
    }
    
    printf("Connecting to WiFi network: %s\n", MBED_CONF_APP_WIFI_SSID);
    
    int ret = wifi->connect(MBED_CONF_APP_WIFI_SSID, MBED_CONF_APP_WIFI_PASSWORD, NSAPI_SECURITY_WPA_WPA2);
    if (ret != 0) {
        printf("WiFi connection failed (error %d)\n", ret);
        if (ret == NSAPI_ERROR_AUTH_FAILURE) {
            printf("Authentication failed - check password\n");
        }
        return;
    }
    
    printf("Connected to WiFi\n");
    printf("IP address: %s\n", wifi->get_ip_address());
}

