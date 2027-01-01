import serial
import time

port= serial.Serial()
port.port="COM4"
port.baudrate=115200
port.timeout=2
port.dtr= False
port.rts= False
port.open()

port.write(b'i')
answer=port.readline()

parts= answer.decode().split()
for i in range(len(parts)):
    if parts[i].startswith('batt_mv='):
     battery = int(parts[i].split("=")[1])/1000
    if parts[i].startswith('charging='):
     charging = int(parts[i].split("=")[1])
print("Battery:", battery, "V")
print("Charging:", charging)

choice = input("Do you want to start the battery test? (y/n): ")
if choice.lower() == 'y':
    port.write(b'e')
    time.sleep(1)
    port.write(b'i')
    answer=port.readline()
    print(answer.decode())

port.close()